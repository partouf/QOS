// Host test of pkg's Ubuntu part (Src/user/pkg/ubuntu: the release file's
// signature, package lists, dependencies, compression, .deb files, the
// resolver; tools/tests/run.sh)
//
// With arguments, on real files instead:
//   ubuntu release FILE            is this InRelease Ubuntu's?
//   ubuntu plan NAME PACKAGES...   what installing NAME takes, from unpacked lists
//   ubuntu deb FILE                a .deb file's entries
#include "deb_file.h"
#include "debian_versions.h"
#include "decompressor.h"
#include "dependencies.h"
#include "from_qos.h"
#include "package_list.h"
#include "release_file.h"
#include "rooted_paths.h"
#include "stanzas.h"
#include "ubuntu_resolver.h"

#include <openssl/evp.h>
#include <zstd.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <sstream>

#include "archive_key.h"

namespace {

using namespace std::literals;

int checks = 0;
int failed = 0;

void check(const bool ok, const std::string &what)
{
	++checks;
	if (!ok) {
		++failed;
		std::printf("FAILED: %s\n", what.c_str());
	}
}

std::string file_text(const char *path)
{
	std::ifstream file{path, std::ios::binary};
	std::ostringstream text;
	text << file.rdbuf();
	return text.str();
}

void test_stanzas()
{
	const auto text = "Package: a\nDepends: b,\n c\nVersion: 1\n\n\nPackage: d\nDescription: x\n y\n"s;
	std::size_t at = 0;
	const auto first = pkg::ubuntu::next_stanza(text, at);
	const auto second = pkg::ubuntu::next_stanza(text, at);
	check(pkg::ubuntu::field(first, "Depends") == "b,\n c" && pkg::ubuntu::field(first, "Version") == "1", "stanzas: fields");
	check(pkg::ubuntu::field(first, "Pack").empty() && pkg::ubuntu::field(second, "Version").empty(), "stanzas: no such field");
	check(pkg::ubuntu::field(second, "Package") == "d" && pkg::ubuntu::next_stanza(text, at).empty(), "stanzas: the end");
	check(pkg::ubuntu::without_field(second, "Description") == "Package: d\n", "stanzas: without a field");
	const auto needs = pkg::ubuntu::needs_of("Pre-Depends: libc6 (>= 2.38)\nDepends: perl:any, x (<< 1:2~) | y [amd64],\n z(=3)\n");
	check(needs.size() == 4 && needs[0][0].relation == ">=" && needs[0][0].version == "2.38" && needs[1][0].name == "perl"
		&& needs[2].size() == 2 && needs[2][0].version == "1:2~" && needs[2][1].name == "y" && needs[3][0].name == "z"
		&& needs[3][0].version == "3", "dependencies: parsed");
	using pkg::ubuntu::compare_debian_versions;
	check(compare_debian_versions("1:1.0-1", "2.0-1") > 0 && compare_debian_versions("1.0~rc1", "1.0") < 0
		&& compare_debian_versions("2.43.0-1ubuntu7.10", "2.43.0-1ubuntu7.5") > 0 && compare_debian_versions("1.0-1", "1.0-1") == 0, "versions: Debian's order");
	const auto older = pkg::ubuntu::relations_in("a (<< 2.0), b (= 2.0), c");
	check(older.size() == 3 && pkg::ubuntu::is_met_by(older[0].front(), "1.9") && !pkg::ubuntu::is_met_by(older[0].front(), "2.0")
		&& pkg::ubuntu::is_met_by(older[1].front(), "2.0") && pkg::ubuntu::is_met_by(older[2].front(), "9"), "relations: met by a version");
}

void test_paths()
{
	using namespace pkg::ubuntu::paths;
	check(from_root("./bin/ls") == "usr/bin/ls" && from_root("lib/x86_64-linux-gnu/a") == "usr/lib/x86_64-linux-gnu/a"
		&& from_root("usr/bin/x") == "usr/bin/x" && from_root("libexec/x") == "libexec/x", "paths: the merged usr");
	check(!from_root("../x") && !from_root("usr/../../x") && !from_root("usr//x") && !from_root(""), "paths: outside refused");
	check(link_target("usr/bin/vi", "/etc/alternatives/vi") == "../../etc/alternatives/vi", "paths: an absolute target");
	check(link_target("usr/lib/libz.so", "libz.so.1") == "libz.so.1", "paths: a relative target stays");
	check(link_target("usr/lib/a/libm.so", "/lib/a/libm.so.6") == "libm.so.6", "paths: a target in the merged usr");
	check(link_target("usr/lib/a/libm.so", "../../../lib/a/libm.so.6") == "libm.so.6", "paths: a relative one there");
	check(!link_target("usr/bin/x", "../../../etc/passwd"), "paths: a target outside refused");
	check(link_target("usr/share/doc/a", "/usr/share/doc/b") == "b", "paths: a target beside it");
}

void test_filter()
{
	const auto text = "Package: a\nMaintainer: x\nTask: y,\n z\nDepends: b,\n c\nMD5sum: 1\nDescription: d\n\nPackage: e\n"s;
	for (const std::size_t piece : {std::size_t{1}, std::size_t{7}, text.size()}) {
		pkg::ubuntu::ListFilter filter;
		std::string kept;
		for (std::size_t at = 0; at < text.size(); at += piece) {
			filter.add(std::string_view{text}.substr(at, piece));
			kept += filter.take();
		}
		filter.finish();
		kept += filter.take();
		check(kept == "Package: a\nDepends: b,\n c\nDescription: d\n\nPackage: e\n", "filter: pieces of " + std::to_string(piece));
	}
	const pkg::ubuntu::PackageList list{{"Package: git\nVersion: 1.0\nDescription: old\n\nPackage: gitk\nVersion: 1\nProvides: g (= 2)\n"
		"Description: Git's\n", "Package: git\nVersion: 1.1\nDescription: new\n\nPackage: tig\nVersion: 1\nDescription: for GIT\n"}};
	check(pkg::ubuntu::field(list.find("git"), "Version") == "1.1" && list.packages().size() == 3, "list: the newest version");
	check(list.find("gi").empty() && list.providers_of("g").size() == 1, "list: providers");
	const auto found = list.search("git");
	check(found.size() == 3 && found[0].name == "git" && found[1].name == "gitk" && found[2].name == "tig", "list: search");
}

pkg::ubuntu::InstalledDebs installed_from(const std::vector<std::pair<std::string, bool>> &stanzas)
{
	pkg::ubuntu::InstalledDebs installed;
	for (const auto &[stanza, is_automatic] : stanzas) {
		installed[std::string{pkg::ubuntu::field(stanza, "Package")}] = {.stanza = stanza, .is_automatic = is_automatic};
	}
	return installed;
}

std::string names_of(const std::expected<std::vector<pkg::ubuntu::DebStep>, std::string> &steps)
{
	if (!steps) {
		return "error: " + steps.error();
	}
	std::string names;
	for (const auto &step : *steps) {
		names += (names.empty() ? "" : " ") + step.name + (step.is_automatic ? "(a)" : "");
	}
	return names;
}

void test_resolver()
{
	const pkg::ubuntu::PackageList list{{"Package: libc6\nVersion: 2.39-0ubuntu8\n\n"
		"Package: debconf\nVersion: 1.5\nProvides: debconf-2.0\n\n"
		"Package: app\nVersion: 2.0\nDepends: libc6 (>= 2.38), libx1 (>= 1.0), first | second, debconf (>= 0.5) | debconf-2.0, virt\n\n"
		"Package: libx1\nVersion: 1.2\nDepends: libc6 (>= 2.4)\n\n"
		"Package: a-user\nVersion: 1\nDepends: second\n\nPackage: second\nVersion: 1\n\nPackage: first\nVersion: 1\n\n"
		"Package: real\nVersion: 1\nProvides: virt\n\n"
		"Package: versioned\nVersion: 1\nDepends: virt (>= 1)\n\n"
		"Package: breaker\nVersion: 1\nBreaks: app (<< 3)\n\n"
		"Package: new-c\nVersion: 1\nDepends: libc6 (>= 9)\n\n"
		"Package: newer\nVersion: 1\nDepends: libx1 (>= 1.1)\n"}};
	const std::vector<std::string> app{"app"};
	auto plan = pkg::ubuntu::plan_install(app, list, {});
	check(plan && plan->size() == 4 && plan->back().name == "app" && !plan->back().is_automatic
		&& std::ranges::contains(*plan, "first"s, &pkg::ubuntu::DebStep::name)
		&& std::ranges::contains(*plan, "real"s, &pkg::ubuntu::DebStep::name), "resolver: app: " + names_of(plan));
	const auto both = pkg::ubuntu::plan_install(std::vector{"a-user"s, "app"s}, list, {});
	check(both && both->size() == 5, "resolver: an alternative that is there is enough: " + names_of(both));
	const auto fails = [&](const std::string &name, const pkg::ubuntu::InstalledDebs &installed) {
		return !pkg::ubuntu::plan_install(std::vector{name}, list, installed);
	};
	check(fails("libc6", {}) && fails("nothing", {}) && fails("virt", {}), "resolver: QOS's, unknown and virtual names");
	check(fails("new-c", {}), "resolver: a newer C library than there is");
	check(fails("versioned", {}), "resolver: a provide without a version meets no versioned need");
	const auto old = "Package: libx1\nVersion: 1.0\nDepends: libc6\n"s;
	const auto old_app = "Package: app\nVersion: 1.0\nDepends: libx1\n"s;
	const auto installed = installed_from({{old, true}, {old_app, false}});
	check(fails("breaker", installed), "resolver: Breaks");
	check(names_of(pkg::ubuntu::plan_install(std::vector{"newer"s}, list, installed)) == "libx1(a) newer", "resolver: a dependency upgraded");
	const auto upgrade = pkg::ubuntu::plan_upgrade({}, list, installed);
	check(upgrade && upgrade->size() == 4 && upgrade->back().replaces == "1.0" && !upgrade->back().is_automatic,
		"resolver: upgrade: " + names_of(upgrade));
	check(pkg::ubuntu::dependents_of(std::vector{"libx1"s}, installed) == app, "resolver: app needs libx1");
	check(pkg::ubuntu::dependents_of(std::vector{"libx1"s, "app"s}, installed).empty(), "resolver: both together");
	check(pkg::ubuntu::unneeded(installed).empty(), "resolver: nothing unneeded");
	check(pkg::ubuntu::unneeded(installed_from({{old, true}})) == std::vector{"libx1"s}, "resolver: libx1 unneeded");
	const std::string_view stanzas[] = {old, "Package: x\nDepends: libstdc++6\n"};
	check(pkg::ubuntu::needs_from_qos(stanzas) == std::set{"linux-gcc-runtime"s, "linux-runtime"s}, "resolver: QOS's packages");
}

// A tar archive's entries, as text
class Collector : public pkg::TarSink {
public:
	bool begin_file(const std::string_view path, const std::uint64_t size, const std::uint32_t mode) override
	{
		add("file", path, std::to_string(size) + (mode & 0111 ? " x" : ""));
		return true;
	}
	bool file_data(const std::span<const std::byte> bytes) override
	{
		data.append(reinterpret_cast<const char *>(bytes.data()), bytes.size());
		return true;
	}
	bool end_file() override { return true; }
	bool directory(const std::string_view path) override { return add("dir", path, ""); }
	bool symbolic_link(const std::string_view path, const std::string_view target) override { return add("link", path, target); }
	bool hard_link(const std::string_view path, const std::string_view file) override { return add("same", path, file); }

	std::string entries;
	std::string data;

private:
	bool add(const std::string_view kind, const std::string_view path, const std::string_view more)
	{
		entries += std::string{kind} + " " + std::string{path} + " " + std::string{more} + "\n";
		return true;
	}
};

std::string tar_entry(const std::string &path, const char type, const std::string &data, const std::string &target, const int mode)
{
	std::string block(512, '\0');
	const auto put = [&block](const std::size_t at, const std::string &text) { block.replace(at, text.size(), text); };
	char number[16];
	put(0, path);
	std::snprintf(number, sizeof(number), "%07o", mode);
	put(100, number);
	std::snprintf(number, sizeof(number), "%011zo", data.size());
	put(124, number);
	block[156] = type;
	put(157, target);
	put(257, "ustar  ");
	put(148, "        ");
	unsigned sum = 0;
	for (const char c : block) {
		sum += static_cast<unsigned char>(c);
	}
	std::snprintf(number, sizeof(number), "%06o", sum);
	put(148, number);
	block += data;
	block.resize((block.size() + 511) / 512 * 512);
	return block;
}

std::string compressed(const std::string &text)
{
	std::string out(ZSTD_compressBound(text.size()), '\0');
	out.resize(ZSTD_compress(out.data(), out.size(), text.data(), text.size(), 3));
	return out;
}

std::string member(const std::string &name, const std::string &data)
{
	char header[61];
	std::snprintf(header, sizeof(header), "%-16s%-12s%-6s%-6s%-8s%-10zu`\n", name.c_str(), "0", "0", "0", "100644", data.size());
	return header + data + (data.size() % 2 != 0 ? "\n" : "");
}

bool read_deb(const std::string &deb, const std::size_t piece, Collector &control, Collector &data, std::string &error)
{
	pkg::ubuntu::DebFile file{control, data};
	for (std::size_t at = 0; at < deb.size(); at += piece) {
		if (!file.add(std::as_bytes(std::span{deb}.subspan(at, std::min(piece, deb.size() - at))))) {
			error = file.error();
			return false;
		}
	}
	return file.is_complete();
}

void test_deb()
{
	const std::string end(1024, '\0');
	const std::string long_name = "./usr/share/" + std::string(120, 'n');
	const auto control_tar = tar_entry("./control", '0', "Package: a\n", "", 0644) + end;
	const auto data_tar = tar_entry("./usr/bin/", '5', "", "", 0755) + tar_entry("./usr/bin/perl", '0', "perl!", "", 0755)
		+ tar_entry("./usr/bin/perl5", '1', "", "./usr/bin/perl", 0755) + tar_entry("./usr/bin/p", '2', "", "perl", 0777)
		+ tar_entry("././@LongLink", 'L', long_name + '\0', "", 0) + tar_entry("x", '0', "", "", 0644)
		+ tar_entry("././@LongLink", 'K', std::string(110, 't') + '\0', "", 0) + tar_entry("./l", '2', "", "t", 0777) + end;
	const auto deb = "!<arch>\n" + member("debian-binary", "2.0\n") + member("control.tar.zst", compressed(control_tar))
		+ member("data.tar.zst/", compressed(data_tar));
	const auto expected = "dir usr/bin \nfile usr/bin/perl 5 x\nsame usr/bin/perl5 usr/bin/perl\nlink usr/bin/p perl\nfile "
		+ long_name.substr(2) + " 0\nlink l " + std::string(110, 't') + "\n";
	for (const std::size_t piece : {std::size_t{1}, std::size_t{61}, deb.size()}) {
		Collector control;
		Collector data;
		std::string error;
		check(read_deb(deb, piece, control, data, error) && control.data == "Package: a\n" && data.data == "perl!" && data.entries == expected,
			"deb: pieces of " + std::to_string(piece) + ": " + error + "\n" + data.entries);
	}
	const auto refused = [](const std::string &bad, const char *what) {
		Collector control;
		Collector data;
		std::string error;
		check(!read_deb(bad, 100, control, data, error), "deb refused: "s + what);
	};
	refused("!<arch>\n" + member("data.tar.zst", compressed(data_tar)), "no control archive");
	refused(deb.substr(0, deb.size() - 20), "cut short");
	refused("!<arch>\n" + member("control.tar.zst", compressed(control_tar.substr(0, 700))) + member("data.tar.zst", compressed(data_tar)),
		"its control archive cut short");
	auto damaged = deb;
	damaged[deb.size() - 60] ^= 0x55;
	refused(damaged, "damaged");
	refused("nothing at all", "not one");
}

void test_key()
{
	// the v4 fingerprint: SHA-1 of the key packet made from archive_key.h's numbers
	namespace key = pkg::ubuntu::archive_key;
	std::string body = "\x04"s;
	for (int shift = 24; shift >= 0; shift -= 8) {
		body += static_cast<char>(key::CREATED >> shift);
	}
	body += "\x01\x10\x00"s;	// RSA; the modulus has 4096 bits
	for (std::size_t at = 0; at < key::MODULUS.size(); at += 2) {
		body += static_cast<char>(std::stoi(std::string{key::MODULUS.substr(at, 2)}, nullptr, 16));
	}
	body += "\x00\x11\x01\x00\x01"s;
	const auto packet = "\x99"s + static_cast<char>(body.size() >> 8) + static_cast<char>(body.size()) + body;
	unsigned char digest[EVP_MAX_MD_SIZE];
	unsigned length = 0;
	EVP_Digest(packet.data(), packet.size(), digest, &length, EVP_sha1(), nullptr);
	std::string hex;
	for (unsigned i = 0; i < length; ++i) {
		char two[3];
		std::snprintf(two, sizeof(two), "%02x", digest[i]);
		hex += two;
	}
	check(hex == "f6ecb3762474eda9d21b7022871920d1991bc93c", "key: Ubuntu's 2018 archive key: " + hex);
}

void test_release()
{
	// Ubuntu 24.04's own, of its release day
	const auto packed = file_text("tools/tests/data/ubuntu_InRelease.xz");
	std::string text;
	pkg::ubuntu::Decompressor unpack{[&text](const std::span<const std::byte> bytes) {
		text.append(reinterpret_cast<const char *>(bytes.data()), bytes.size());
		return true;
	}};
	check(unpack.add(std::as_bytes(std::span{packed})) && unpack.is_complete(), "release: unpacked from xz: " + unpack.error());
	const auto release = pkg::ubuntu::ReleaseFile::verified(text);
	check(release.has_value(), "release: Ubuntu's signature" + (release ? ""s : ": " + release.error()));
	if (release) {
		const auto list = release->file("main/binary-amd64/Packages.xz");
		check(release->suite() == "noble" && release->made_at() == 1714057833, "release: suite, date "
			+ std::to_string(release->made_at().value_or(0)));
		check(list && list->size == 1401160 && list->sha256.size() == 64, "release: a list's entry");
		check(!release->file("binary-amd64/Packages.xz") && !release->file("main/binary-amd64/nothing"), "release: no such list");
	}
	const auto refused = [&text](const std::string &from, const std::string &to, const char *what) {
		auto changed = text;
		const auto at = changed.find(from);
		check(at != std::string::npos, "release: has " + from);
		changed.replace(at, from.size(), to);
		check(!pkg::ubuntu::ReleaseFile::verified(changed), "release refused: "s + what);
	};
	refused("Suite: noble", "Suite: nobel", "another suite");
	refused("\n\nOrigin:", "\n\nSHA256: 1\nOrigin:", "a line more");
	refused("-----BEGIN PGP SIGNATURE-----", "-----BEGIN PGP SIGNATURE----", "no signature");
	check(!pkg::ubuntu::ReleaseFile::verified("") && !pkg::ubuntu::ReleaseFile::verified("Suite: noble\n"), "release refused: unsigned");
	check(!pkg::ubuntu::ReleaseFile::verified("Suite: x\n" + text), "release refused: text in front");
}

int plan_of(const char *name, const std::span<char *> files)
{
	std::vector<std::string> lists;
	for (const auto *const file : files) {
		pkg::ubuntu::ListFilter filter;
		filter.add(file_text(file));
		filter.finish();
		lists.push_back(filter.take());
		std::printf("%s: %zu bytes kept\n", file, lists.back().size());
	}
	const pkg::ubuntu::PackageList list{std::move(lists)};
	std::printf("%zu packages\n%s\n", list.packages().size(), names_of(pkg::ubuntu::plan_install(std::vector{std::string{name}}, list, {})).c_str());
	return 0;
}

} // namespace

int main(const int count, char **arguments)
{
	if (count == 3 && arguments[1] == "release"sv) {
		const auto release = pkg::ubuntu::ReleaseFile::verified(file_text(arguments[2]));
		std::printf("%s\n", release ? std::string{release->suite()}.c_str() : release.error().c_str());
		return release ? 0 : 1;
	}
	if (count >= 4 && arguments[1] == "plan"sv) {
		return plan_of(arguments[2], std::span{arguments + 3, static_cast<std::size_t>(count - 3)});
	}
	if (count == 3 && arguments[1] == "deb"sv) {
		Collector control;
		Collector data;
		std::string error;
		const bool ok = read_deb(file_text(arguments[2]), 65536, control, data, error);
		std::printf("%s%s%s\n", control.entries.c_str(), data.entries.c_str(), ok ? "complete" : error.c_str());
		return ok ? 0 : 1;
	}
	test_stanzas();
	test_paths();
	test_filter();
	test_resolver();
	test_deb();
	test_key();
	test_release();
	std::printf("ubuntu: %d checks, %d failed\n", checks, failed);
	return failed;
}
