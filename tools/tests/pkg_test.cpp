// Host test of pkg's pure parts (Src/user/pkg: manifest.cpp,
// package_versions.cpp, resolver.cpp, tar_reader.cpp, records.cpp;
// tools/tests/run.sh)
#include "manifest.h"
#include "package_versions.h"
#include "records.h"
#include "resolver.h"
#include "tar_reader.h"

#include <cstdio>
#include <cstring>
#include <set>
#include <string>
#include <vector>

namespace {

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

const std::string SHA_A(64, 'a');
const std::string SHA_B(64, 'b');

std::string manifest_text(const std::string &name, const std::string &version, const std::string &provides,
	const std::string &needs)
{
	return R"({"format":2,"name":")" + name + R"(","version":")" + version + R"(","release":"qos-1","arch":"x86_64",
		"summary":"test","provides":[)" + provides + R"(],"needs":[)" + needs + R"(],"commands":["bin/)" + name + R"("],
		"archive":{"name":")" + name + "-" + version + R"(.tar.gz","size":100,"sha256":")" + SHA_A + R"("},
		"files":[{"path":"bin/)" + name + R"(","size":10,"sha256":")" + SHA_B + R"(","executable":true},
		         {"path":"share/doc/README","size":0,"sha256":")" + SHA_A + R"("}]})";
}

void test_manifest()
{
	const auto manifest = pkg::parse_manifest(manifest_text("hello", "1.0.100", R"({"library":"libhello.so"})",
		R"({"library":"libgreet.so"},{"module":"fs"},{"export":"_ZN2fs4readE"})"));
	check(manifest.has_value(), "manifest: parsed" + (manifest ? std::string{} : ": " + manifest.error()));
	if (manifest) {
		check(manifest->name == "hello" && manifest->version == "1.0.100" && manifest->release == "qos-1", "manifest: fields");
		check(manifest->provides.size() == 1 && manifest->provides[0].kind == pkg::NeedKind::LIBRARY, "manifest: provides");
		check(manifest->needs.size() == 3 && manifest->needs[1] == pkg::Need{pkg::NeedKind::MODULE, "fs"}
			&& manifest->needs[2].kind == pkg::NeedKind::EXPORT, "manifest: needs");
		check(manifest->files.size() == 2 && manifest->files[0].is_executable && !manifest->files[1].is_executable,
			"manifest: files");
		check(manifest->archive.size == 100 && manifest->commands == std::vector<std::string>{"bin/hello"}, "manifest: archive, commands");
	}
	const auto refuse = [](std::string text, const char *what) {
		check(!pkg::parse_manifest(std::move(text)).has_value(), std::string{"manifest refused: "} + what);
	};
	auto unsafe = manifest_text("hello", "1.0.0", "", "");
	unsafe.replace(unsafe.find("share/doc/README"), 16, "../../etc/passwd");
	refuse(unsafe, "a path with ..");
	auto absolute = manifest_text("hello", "1.0.0", "", "");
	absolute.replace(absolute.find("share/doc/README"), 16, "/etc/x");
	refuse(absolute, "an absolute path");
	refuse(manifest_text("Hello", "1.0.0", "", ""), "a name in capitals");
	refuse(manifest_text("hello", "1.0.0", "", R"("glibc")"), "a need of no kind");
	refuse(manifest_text("hello", "1.0.0", R"({"module":"x"})", ""), "provides a module");
	auto twice = manifest_text("hello", "1.0.0", "", "");
	twice.replace(twice.find("share/doc/README"), 16, "bin/hello");
	refuse(twice, "a file listed twice");
	auto bad_hash = manifest_text("hello", "1.0.0", "", "");
	bad_hash.replace(bad_hash.find(SHA_B), 64, std::string(64, 'B'));
	refuse(bad_hash, "a hash in capitals");
	auto other_format = manifest_text("hello", "1.0.0", "", "");
	other_format.replace(other_format.find("\"format\":2"), 10, "\"format\":1");
	refuse(other_format, "format 1 (needs as text)");
	const auto versioned = pkg::parse_manifest(manifest_text("hello", "1.0.100", R"({"library":"libhello.so"},{"library":"libhi.so","version":"2.0.0"})",
		R"({"library":"libgreet.so","at_least":"1.0.0"},{"package":"zlib","at_least":"1.3.100"})"));
	check(versioned && versioned->provides[0].version == "1.0.100" && versioned->provides[1].version == "2.0.0",
		"manifest: a provided library's version, the package's unless given");
	check(versioned && versioned->needs[0] == pkg::Need{pkg::NeedKind::LIBRARY, "libgreet.so", "1.0.0"}
		&& versioned->needs[1] == pkg::Need{pkg::NeedKind::PACKAGE, "zlib", "1.3.100"}, "manifest: needs with at_least");
	refuse(manifest_text("hello", "1.0.0", "", R"({"module":"fs","at_least":"1.0.0"})"), "a module with a version");
	refuse(manifest_text("hello", "1.0.0", "", R"({"library":"libgreet.so","at_least":"1.0"})"), "at_least not MAJOR.MINOR.PATCH");
	refuse(manifest_text("hello", "1.0.0", "", R"({"library":"libgreet.so","module":"fs"})"), "a need of two kinds");
	refuse(manifest_text("hello", "1.0.0", "", R"({"library":"lib/greet.so"})"), "a library name with '/'");
	for (const char *text : {"so:libgreet.so>=1.0.0", "module:fs", "package:zlib>=1.3.100", "export:_ZN2fs4readE"}) {
		const auto need = pkg::parse_need(text);
		check(need && pkg::to_text(*need) == text, std::string{"needs as text: "} + text);
	}
	const auto provided = pkg::parse_need("so:libgreet.so=1.0.0");
	check(provided && provided->version == "1.0.0" && pkg::to_text(*provided, true) == "so:libgreet.so=1.0.0", "provided as text");
	check(!pkg::parse_need("so:libgreet.so>1.0.0") && !pkg::parse_need("module:fs>=1.0.0"), "needs as text refused");
	auto described = manifest_text("hello", "1.0.0", "", "");
	described.replace(described.find("\"summary\""), 0, R"("description":"line one\nline two","category":"net",)");
	const auto with_description = pkg::parse_manifest(described);
	check(with_description && with_description->description == "line one\nline two" && with_description->category == "net",
		"manifest: description and category");
	check(pkg::parse_manifest(manifest_text("hello", "1.0.0", "", "")).value_or(pkg::Manifest{}).category.empty(),
		"manifest: no category");
	auto bad_category = manifest_text("hello", "1.0.0", "", "");
	bad_category.replace(bad_category.find("\"summary\""), 0, R"("category":"Net Tools",)");
	refuse(bad_category, "a category with capitals and a space");
	auto not_executable = manifest_text("hello", "1.0.0", "", "");
	not_executable.replace(not_executable.find("\"executable\":true"), 17, "\"executable\":false");
	refuse(not_executable, "a command that isn't executable");

	check(pkg::is_safe_path("bin/x") && pkg::is_safe_path("a b/c.d") && !pkg::is_safe_path("bin//x")
		&& !pkg::is_safe_path("./x") && !pkg::is_safe_path("x/") && !pkg::is_safe_path(""), "safe paths");
	check(pkg::is_package_name("zlib") && !pkg::is_package_name("ab") && !pkg::is_package_name("-ab")
		&& !pkg::is_package_name("a_b"), "package names");
}

void test_versions()
{
	using pkg::compare_versions;
	const auto newer = [](const char *a, const char *b) { return compare_versions(a, b) == std::strong_ordering::greater; };
	check(newer("1.10", "1.9"), "versions: 1.10 > 1.9");
	check(newer("1.3.101", "1.3.100"), "versions: a rebuild (revision 1)");
	check(newer("1.3.200", "1.3.199"), "versions: upstream 1.3.2 after 1.3.1's 99th rebuild");
	check(newer("1.10.0", "1.9.0"), "versions: 1.10.0 > 1.9.0");
	check(newer("1.0.1", "1.0a"), "versions: digits after letters");
	check(newer("1.0.1", "1.0"), "versions: longer");
	check(compare_versions("1.01", "1.1") == std::strong_ordering::equal, "versions: leading zeros");
	check(newer("2.0", "10.0") == false, "versions: 2.0 < 10.0");
	check(pkg::is_package_version("1.3.100") && pkg::is_package_version("0.0.0"), "package versions: semver");
	check(!pkg::is_package_version("1.3") && !pkg::is_package_version("1.3.1.2") && !pkg::is_package_version("1.03.1")
		&& !pkg::is_package_version("1.3.1-rc.1") && !pkg::is_package_version("1.3.x"), "package versions: not semver core");
	auto bad_version = manifest_text("hello", "1.0-1", "", "");
	check(!pkg::parse_manifest(bad_version), "manifest refused: a version that isn't MAJOR.MINOR.PATCH");
	check(newer("8.23.0", "8.9.1"), "versions: 8.23.0 > 8.9.1");
	const pkg::ProductNaming plain{};
	const pkg::ProductNaming per_arch{.prefix = "x86-64-", .suffix = ""};
	const pkg::ProductNaming e350{.prefix = "", .suffix = "-e350"};
	check(plain.product_of("curl") == "curl" && plain.package_of("curl") == "curl", "products: the package's name");
	check(per_arch.product_of("curl") == "x86-64-curl" && per_arch.package_of("x86-64-curl") == "curl"
		&& !per_arch.package_of("curl-e350") && !per_arch.package_of("x86-64-"), "products: a prefix");
	check(e350.package_of("curl-e350") == "curl" && !e350.package_of("x86-64-curl"), "products: a suffix");
}

// A ustar archive made here, as Python's tarfile and GNU tar make them
class TarMaker {
public:
	void file(const std::string &path, const std::string &data, const char type = '0')
	{
		header(path, data.size(), type);
		archive_ += data;
		archive_.append((512 - data.size() % 512) % 512, '\0');
	}
	void directory(const std::string &path) { header(path, 0, '5'); }
	void pax_path(const std::string &path)
	{
		std::string record = " path=" + path + "\n";
		std::size_t length = record.size() + 2;
		while (std::to_string(length).size() + record.size() != length) {
			++length;
		}
		file("PaxHeaders/x", std::to_string(length) + record, 'x');
	}
	void corrupt_last_header() { archive_[last_header_ + 10] ^= 1; }
	std::string finish()
	{
		archive_.append(1024, '\0');
		return archive_;
	}

private:
	void header(const std::string &path, const std::size_t size, const char type)
	{
		std::string block(512, '\0');
		std::string name = path;
		if (name.size() > 100) {
			const auto slash = name.rfind('/', 155);
			std::memcpy(&block[345], name.data(), slash);
			name = name.substr(slash + 1);
		}
		std::memcpy(&block[0], name.data(), std::min<std::size_t>(name.size(), 100));
		std::snprintf(&block[100], 8, "%07o", 0644);
		std::snprintf(&block[124], 12, "%011zo", size);
		block[156] = type;
		std::memcpy(&block[257], "ustar\0" "00", 8);
		std::memset(&block[148], ' ', 8);
		unsigned sum = 0;
		for (const char c : block) {
			sum += static_cast<unsigned char>(c);
		}
		std::snprintf(&block[148], 8, "%06o", sum);
		last_header_ = archive_.size();
		archive_ += block;
	}

	std::string archive_;
	std::size_t last_header_ = 0;
};

class CollectingSink : public pkg::TarSink {
public:
	bool begin_file(const std::string_view path, const std::uint64_t size, std::uint32_t) override
	{
		files.push_back({std::string{path}, {}});
		expected = size;
		return true;
	}
	bool file_data(const std::span<const std::byte> bytes) override
	{
		files.back().second.append(reinterpret_cast<const char *>(bytes.data()), bytes.size());
		return true;
	}
	bool end_file() override { return files.back().second.size() == expected; }
	bool directory(const std::string_view path) override
	{
		directories.emplace_back(path);
		return true;
	}

	std::vector<std::pair<std::string, std::string>> files;
	std::vector<std::string> directories;
	std::uint64_t expected = 0;
};

// The archive fed in pieces of piece bytes
bool read_tar(const std::string &archive, CollectingSink &sink, const std::size_t piece, std::string &error)
{
	pkg::TarReader reader{sink};
	for (std::size_t at = 0; at < archive.size(); at += piece) {
		const auto count = std::min(piece, archive.size() - at);
		if (!reader.add(std::as_bytes(std::span{archive.data() + at, count}))) {
			error = reader.error();
			return false;
		}
	}
	return reader.is_complete();
}

void test_tar()
{
	TarMaker maker;
	maker.directory("./bin/");
	maker.file("./bin/hello", std::string(1000, 'h'));
	maker.file("lib/libgreet.so", "greetings");
	maker.file("share/empty", "");
	const std::string deep = std::string(60, 'd') + "/" + std::string(60, 'e') + "/file";
	maker.file(deep, "deep");
	maker.pax_path("share/a very long name that pax carries " + std::string(120, 'p'));
	maker.file("share/ignored-name", "pax");
	const auto archive = maker.finish();
	for (const std::size_t piece : {std::size_t{1}, std::size_t{7}, std::size_t{512}, std::size_t{100000}}) {
		CollectingSink sink;
		std::string error;
		const bool ok = read_tar(archive, sink, piece, error);
		check(ok, "tar: read in pieces of " + std::to_string(piece) + (error.empty() ? "" : ": " + error));
		check(sink.files.size() == 5 && sink.directories == std::vector<std::string>{"bin"}, "tar: entries, piece "
			+ std::to_string(piece));
		if (sink.files.size() == 5) {
			check(sink.files[0].first == "bin/hello" && sink.files[0].second == std::string(1000, 'h'), "tar: bin/hello");
			check(sink.files[1].second == "greetings" && sink.files[2].second.empty(), "tar: small and empty files");
			check(sink.files[3].first == deep, "tar: a name with its ustar prefix");
			check(sink.files[4].first.starts_with("share/a very long name") && sink.files[4].second == "pax", "tar: a pax path");
		}
	}
	TarMaker link_maker;
	link_maker.file("bin/x", "", '2');
	CollectingSink link_sink;
	std::string error;
	check(!read_tar(link_maker.finish(), link_sink, 512, error) && error.find("link") != std::string::npos, "tar: a link refused");
	TarMaker broken;
	broken.file("bin/x", "x");
	broken.corrupt_last_header();
	CollectingSink broken_sink;
	check(!read_tar(broken.finish(), broken_sink, 512, error) && error.find("checksum") != std::string::npos,
		"tar: a wrong checksum refused");
	TarMaker cut;
	cut.file("bin/x", std::string(600, 'x'));
	auto cut_archive = cut.finish();
	cut_archive.resize(700);
	CollectingSink cut_sink;
	check(!read_tar(cut_archive, cut_sink, 512, error), "tar: cut short is not complete");
}

void test_records()
{
	const pkg::PackageState state{.application_id = "greet", .refreshed = 1766448000,
		.versions = {{"1.0.100", false}, {"0.9.0", true}}};
	const auto state_back = pkg::parse_state(pkg::format_state(state));
	check(state_back && state_back->application_id == "greet" && state_back->refreshed == 1766448000
		&& state_back->versions.size() == 2 && state_back->versions[1].is_withdrawn, "records: state");
	check(!pkg::parse_state("refreshed x\n"), "records: a bad state refused");

	const std::vector<pkg::RemoteFile> remote{{"f1", 10, SHA_A, "greet-1.0.tar.gz"}, {"f2", 3, "", "a name with spaces"}};
	const auto remote_back = pkg::parse_remote_files(pkg::format_remote_files(remote));
	check(remote_back && remote_back->size() == 2 && (*remote_back)[1].name == "a name with spaces"
		&& (*remote_back)[1].sha256.empty(), "records: remote files");

	pkg::InstalledPackage installed{.name = "greet", .version = "1.0.100", .reason = pkg::Reason::DEPENDENCY,
		.installed_at = 5, .provides = {{pkg::NeedKind::LIBRARY, "libgreet.so", "1.0.100"}},
		.needs = {{pkg::NeedKind::MODULE, "fs"}, {pkg::NeedKind::LIBRARY, "libz.so", "1.3.0"}}, .commands = {"greet"}, .library_directory = "data/pkg/greet/lib",
		.files = {{"lib/libgreet.so", 9, SHA_A, false}, {"bin/my greet", 1, SHA_B, true}}};
	const auto installed_back = pkg::parse_installed(pkg::format_installed(installed));
	check(installed_back && installed_back->reason == pkg::Reason::DEPENDENCY && installed_back->provides == installed.provides
		&& installed_back->needs == installed.needs && installed_back->commands == installed.commands
		&& installed_back->library_directory == installed.library_directory && installed_back->files.size() == 2
		&& installed_back->files[1].path == "bin/my greet" && installed_back->files[1].is_executable, "records: installed");
	auto unlinked = installed;
	unlinked.is_linked = false;
	const auto unlinked_back = pkg::parse_installed(pkg::format_installed(unlinked));
	check(installed_back && installed_back->is_linked && unlinked_back && !unlinked_back->is_linked, "records: --no-links kept");
	check(!pkg::parse_installed("name greet\nversion 1\nfile 1 abc x ../x\n"), "records: an unsafe installed path refused");

	auto system = installed;
	system.files.push_back({.path = "bin/linux", .size = 7, .sha256 = SHA_B, .is_executable = true, .is_system = true});
	system.files.push_back({.path = "data/linux/lib/libc.so.6", .size = 8, .sha256 = SHA_A, .is_system = true});
	system.replaced = {"bin/linux"};
	const auto system_back = pkg::parse_installed(pkg::format_installed(system));
	check(system_back && system_back->files.size() == 4 && system_back->files[2].is_system && system_back->files[2].is_executable
		&& system_back->files[3].is_system && !system_back->files[3].is_executable && !system_back->files[0].is_system
		&& system_back->replaced == std::vector<std::string>{"bin/linux"}, "records: system files and replaced kept");
	check(!pkg::parse_installed("name greet\nversion 1\nfile 1 " + SHA_A + " xs data/pkg/other/x\n"),
		"records: a system file in data/pkg refused");
	check(!pkg::parse_installed("name greet\nversion 1\nfile 1 " + SHA_A + " xq bin/x\n"), "records: an unknown mark refused");
}

void test_system_files()
{
	using pkg::SystemPlace;
	check(pkg::system_place_of("bin/linux") == SystemPlace::QOS_VOLUME && pkg::system_place_of("sbin/sudo") == SystemPlace::QOS_VOLUME
		&& pkg::system_place_of("lib/libz.so") == SystemPlace::QOS_VOLUME && pkg::system_place_of("etc/hosts") == SystemPlace::QOS_VOLUME,
		"system places: the QOS volume's directories");
	check(pkg::system_place_of("bin/123456789012") == SystemPlace::QOS_VOLUME
		&& pkg::system_place_of("bin/1234567890123") == SystemPlace::NONE, "system places: names of up to 12 characters");
	check(pkg::system_place_of("mods/fs") == SystemPlace::QOS_VOLUME && pkg::system_place_of("QKernel") == SystemPlace::QOS_VOLUME
		&& pkg::is_for_next_boot("mods/fs") && pkg::is_for_next_boot("QKernel") && !pkg::is_for_next_boot("sbin/pkg"),
		"system places: QKernel and modules, for the next boot");
	check(pkg::system_place_of("QCore") == SystemPlace::NONE && pkg::system_place_of("mods/a/b") == SystemPlace::NONE
		&& pkg::system_place_of("mods/1234567890123") == SystemPlace::NONE
		&& pkg::system_place_of("bin/a/b") == SystemPlace::NONE && pkg::system_place_of("etc/links.conf") == SystemPlace::NONE
		&& pkg::system_place_of("etc/libpaths") == SystemPlace::NONE && pkg::system_place_of("etc/update.new") == SystemPlace::NONE,
		"system places: refused on the QOS volume");
	check(pkg::system_place_of("data/linux/lib/ld-linux-x86-64.so.2") == SystemPlace::DATA
		&& pkg::system_place_of("data/etc/ssl/cert.pem") == SystemPlace::DATA && pkg::system_place_of("data/pkgs/x") == SystemPlace::DATA,
		"system places: the data partition");
	check(pkg::system_place_of("data/pkg/hello/bin/x") == SystemPlace::NONE && pkg::system_place_of("data/pkg") == SystemPlace::NONE
		&& pkg::system_place_of("data/var/pkg/lock") == SystemPlace::NONE && pkg::system_place_of("data/../etc/x") == SystemPlace::NONE
		&& pkg::system_place_of("/bin/x") == SystemPlace::NONE, "system places: pkg's own and unsafe ones refused");

	auto text = manifest_text("linux", "1.0.0", "", "");
	const std::string files_start = R"("files":[)";
	auto with_system = text;
	with_system.insert(with_system.find(files_start) + files_start.size(),
		R"({"path":"sbin/linux","size":7,"sha256":")" + SHA_B + R"(","executable":true,"system":true},)");
	const auto manifest = pkg::parse_manifest(with_system);
	check(manifest && manifest->files.size() == 3 && manifest->files[0].is_system && manifest->files[0].path == "sbin/linux"
		&& !manifest->files[1].is_system, "manifest: a system file" + (manifest ? std::string{} : ": " + manifest.error()));
	auto bad_place = text;
	bad_place.insert(bad_place.find(files_start) + files_start.size(),
		R"({"path":"QCore2","size":7,"sha256":")" + SHA_B + R"(","system":true},)");
	check(!pkg::parse_manifest(bad_place), "manifest refused: QCore2 as a system file");
	auto twice = text;
	twice.insert(twice.find(files_start) + files_start.size(),
		R"({"path":"bin/linux","size":7,"sha256":")" + SHA_B + R"(","system":true},)");
	check(!pkg::parse_manifest(twice), "manifest refused: a system file at a package file's path");
	auto system_command = text;
	const auto command_file = R"({"path":"bin/linux","size":10,"sha256":")" + SHA_B + R"(","executable":true)";
	system_command.replace(system_command.find(command_file), std::string{command_file}.size(), std::string{command_file} + R"(,"system":true)");
	check(!pkg::parse_manifest(system_command), "manifest refused: a command that is a system file");
}

class FakeSystem : public pkg::SystemView {
public:
	bool has_library(const std::string_view name) const override { return libraries.contains(std::string{name}); }
	bool has_module(const std::string_view name) const override { return modules.contains(std::string{name}); }
	bool has_export(const std::string_view name) const override { return exports.contains(std::string{name}); }

	std::set<std::string> libraries{"libz.so"};
	std::set<std::string> modules{"fs", "channels"};
	std::set<std::string> exports{"_ZN2fs4readE"};
};

pkg::Candidate candidate(const std::string &name, const std::string &version, const std::string &provides,
	const std::string &needs, const bool is_withdrawn = false)
{
	auto manifest = pkg::parse_manifest(manifest_text(name, version, provides, needs));
	if (!manifest) {
		std::printf("bad test manifest: %s\n", manifest.error().c_str());
	}
	return pkg::Candidate{.manifest = *manifest, .is_withdrawn = is_withdrawn};
}

std::vector<std::string> plan_names(const pkg::Plan &plan)
{
	std::vector<std::string> names;
	for (const auto &step : plan.steps) {
		names.push_back(step.manifest.name + "-" + step.manifest.version);
	}
	return names;
}

void test_resolver()
{
	const FakeSystem system;
	pkg::Catalogue catalogue;
	catalogue["greet"] = {candidate("greet", "1.0.0", R"({"library":"libgreet.so"})", R"({"library":"libz.so"})"),
		candidate("greet", "2.0.0", R"({"library":"libgreet.so"})", R"({"module":"nonexistent"})"),
		candidate("greet", "3.0.0", R"({"library":"libgreet.so"})", "", true)};
	catalogue["hello"] = {candidate("hello", "1.0.0", "", R"({"library":"libgreet.so"},{"module":"fs"},{"export":"_ZN2fs4readE"})")};
	catalogue["lonely"] = {candidate("lonely", "1.0.0", "", R"({"library":"libmissing.so"})")};
	catalogue["alpha"] = {candidate("alpha", "1.0.0", R"({"library":"liba.so"})", R"({"library":"libb.so"})")};
	catalogue["beta"] = {candidate("beta", "1.0.0", R"({"library":"libb.so"})", R"({"library":"liba.so"})")};
	pkg::InstalledSet none;

	const std::vector<std::string> hello{"hello"};
	const auto plan = pkg::plan_install(hello, catalogue, none, system);
	check(plan.has_value(), "resolver: hello" + (plan ? std::string{} : ": " + plan.error()));
	if (plan) {
		check(plan_names(*plan) == std::vector<std::string>{"greet-1.0.0", "hello-1.0.0"},
			"resolver: greet 1.0 (2.0 needs a missing module, 3.0 withdrawn) before hello");
		check(plan->steps[0].reason == pkg::Reason::DEPENDENCY && plan->steps[1].reason == pkg::Reason::EXPLICIT,
			"resolver: reasons");
	}
	catalogue["qos-system"] = {candidate("qos-system", "1.0.0", "", R"({"module":"fs"})")};
	const std::vector<std::string> itself{"qos-system"};
	const auto system_plan = pkg::plan_install(itself, catalogue, none, system);
	check(system_plan && plan_names(*system_plan) == std::vector<std::string>{"qos-system-1.0.0"},
		"resolver: a package qos-system beside the running system");
	const std::vector<std::string> lonely{"lonely"};
	const auto missing = pkg::plan_install(lonely, catalogue, none, system);
	check(!missing && missing.error().find("libmissing.so") != std::string::npos, "resolver: a missing library named");
	const std::vector<std::string> unknown{"nothing"};
	check(!pkg::plan_install(unknown, catalogue, none, system), "resolver: an unknown package");
	const std::vector<std::string> alpha{"alpha"};
	const auto cycle = pkg::plan_install(alpha, catalogue, none, system);
	check(cycle && cycle->steps.size() == 2, "resolver: a cycle of two packages");

	catalogue["newer-hello"] = {candidate("newer-hello", "1.0.0", "", R"({"library":"libgreet.so","at_least":"1.5.0"})")};
	const std::vector<std::string> newer_hello{"newer-hello"};
	const auto too_old = pkg::plan_install(newer_hello, catalogue, none, system);
	check(!too_old, "resolver: at_least 1.5.0 refused (2.0 needs a missing module, 3.0 withdrawn)");
	catalogue["new-greet"] = {candidate("new-greet", "1.6.0", R"({"library":"libgreet.so"})", "")};
	const auto new_enough = pkg::plan_install(newer_hello, catalogue, none, system);
	check(new_enough && plan_names(*new_enough) == std::vector<std::string>{"new-greet-1.6.0", "newer-hello-1.0.0"},
		"resolver: at_least picks the provider that is new enough");
	catalogue.erase("new-greet");
	catalogue["zlib-user"] = {candidate("zlib-user", "1.0.0", "", R"({"library":"libz.so","at_least":"9.0.0"})")};
	const std::vector<std::string> zlib_user{"zlib-user"};
	check(pkg::plan_install(zlib_user, catalogue, none, system).has_value(), "resolver: a system library meets any at_least");

	pkg::InstalledSet installed;
	pkg::InstalledPackage old_greet;
	old_greet.name = "greet";
	old_greet.version = "0.5.0";
	old_greet.reason = pkg::Reason::DEPENDENCY;
	old_greet.provides = {{pkg::NeedKind::LIBRARY, "libgreet.so"}};
	installed["greet"] = old_greet;
	const auto with_greet = pkg::plan_install(hello, catalogue, installed, system);
	check(with_greet && plan_names(*with_greet) == std::vector<std::string>{"hello-1.0.0"}, "resolver: an installed provider stays");
	const std::vector<std::string> greet{"greet"};
	check(!pkg::plan_reinstall(greet, catalogue, installed), "resolver: reinstall of a version the cache hasn't");
	check(!pkg::plan_reinstall(hello, catalogue, installed), "resolver: reinstall of what isn't installed");
	installed["greet"].version = "3.0.0";
	const std::vector<std::string> greet_twice{"greet", "greet"};
	const auto again = pkg::plan_reinstall(greet_twice, catalogue, installed);
	check(again && plan_names(*again) == std::vector<std::string>{"greet-3.0.0"} && !again->steps[0].replaces
		&& again->steps[0].reason == pkg::Reason::DEPENDENCY, "resolver: reinstall, once, the installed version (withdrawn too)");
	installed["greet"] = old_greet;
	const auto upgrade = pkg::plan_upgrade({}, catalogue, installed, system);
	check(upgrade && plan_names(*upgrade) == std::vector<std::string>{"greet-1.0.0"}
		&& upgrade->steps[0].replaces == "0.5.0" && upgrade->steps[0].reason == pkg::Reason::DEPENDENCY, "resolver: upgrade");

	catalogue["picky-hello"] = {candidate("picky-hello", "1.0.0", "", R"({"library":"libgreet.so","at_least":"1.0.0"})")};
	old_greet.provides = {{pkg::NeedKind::LIBRARY, "libgreet.so", "0.5.0"}};
	installed["greet"] = old_greet;
	const std::vector<std::string> picky_hello{"picky-hello"};
	const auto with_old_greet = pkg::plan_install(picky_hello, catalogue, installed, system);
	check(with_old_greet && plan_names(*with_old_greet) == std::vector<std::string>{"greet-1.0.0", "picky-hello-1.0.0"},
		"resolver: an installed provider too old is upgraded");

	pkg::InstalledPackage installed_hello;
	installed_hello.name = "hello";
	installed_hello.version = "1.0.0";
	installed_hello.needs = {{pkg::NeedKind::LIBRARY, "libgreet.so"}, {pkg::NeedKind::MODULE, "fs"}};
	installed["hello"] = installed_hello;
	check(pkg::dependents_of("greet", installed, system) == std::vector<std::string>{"hello"}, "resolver: hello needs greet");
	check(pkg::unneeded(installed, system).empty(), "resolver: greet still needed");
	installed.erase("hello");
	check(pkg::unneeded(installed, system) == std::vector<std::string>{"greet"}, "resolver: greet unneeded after hello");
}

} // namespace

int main()
{
	test_manifest();
	test_versions();
	test_tar();
	test_records();
	test_system_files();
	test_resolver();
	std::printf("pkg: %d checks, %d failed\n", checks, failed);
	return failed;
}
