// Host test of the module bce's firmware file reader (Src/modules/bce/
// firmware_file.h; tools/tests/run.sh): the real lib/bce.fw, made by
// tools/bce_firmware.py from third_party/bce/if_bcefw.h, and files broken
// on purpose.
#include "firmware_file.h"

#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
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

namespace firmware = bce::firmware;

std::vector<std::byte> read_file(const char *path)
{
	std::ifstream in{path, std::ios::binary};
	const std::vector<char> characters{std::istreambuf_iterator<char>{in}, std::istreambuf_iterator<char>{}};
	std::vector<std::byte> bytes(characters.size());
	std::memcpy(bytes.data(), characters.data(), characters.size());
	return bytes;
}

void put_word(std::vector<std::byte> &file, const std::uint32_t value)
{
	for (std::uint32_t i = 0; i < 4; ++i) {
		file.push_back(static_cast<std::byte>(value >> (8 * i)));
	}
}

// A small file: every target with one part, the processors a start each
std::vector<std::byte> small_file()
{
	std::vector<std::byte> file{std::byte{'B'}, std::byte{'C'}, std::byte{'F'}, std::byte{'W'}};
	put_word(file, 1);
	put_word(file, 0x060011);
	put_word(file, 3);	// notice "abc", padded
	put_word(file, 5 * 2 + 2);
	for (const char c : std::string{"abc\0", 4}) {
		file.push_back(static_cast<std::byte>(c));
	}
	for (std::uint32_t target = 1; target <= 5; ++target) {
		put_word(file, target);
		put_word(file, 1);	// contents
		put_word(file, firmware::PROCESSOR_VIEW + 0x100);
		put_word(file, 4);
		put_word(file, 0x12345678);
		put_word(file, target);
		put_word(file, 0);	// start
		put_word(file, firmware::PROCESSOR_VIEW + 0x100);
		put_word(file, 0);
	}
	for (std::uint32_t target = 6; target <= 7; ++target) {
		put_word(file, target);
		put_word(file, 1);
		put_word(file, 0);
		put_word(file, 8);
		put_word(file, 1);
		put_word(file, 2);
	}
	return file;
}

void test_real_file(const char *path)
{
	const auto file = read_file(path);
	check(!file.empty(), std::string{"read "} + path);
	const auto parsed = firmware::parse(file);
	check(parsed.has_value(), "the real file parses");
	if (!parsed) {
		return;
	}
	check(parsed->release == 0x060011, "release 6.0.17");
	check(parsed->notice.find("QLogic") != std::string_view::npos, "the notice goes with it");
	// the sizes FreeBSD's header gives for b09 (text + rodata + data + sbss + bss)
	check(firmware::bytes_for(*parsed, firmware::Target::RXP) == 0x9090 + 0x33c + 0x78 + 0x1bc, "RXP's bytes");
	check(firmware::bytes_for(*parsed, firmware::Target::TXP) == 0x3d28 + 0x30 + 0x64 + 0x24c, "TXP's bytes");
	check(firmware::bytes_for(*parsed, firmware::Target::TPAT) == 0x12fc + 0x4 + 0x3c + 0x12b4, "TPAT's bytes");
	check(firmware::bytes_for(*parsed, firmware::Target::COM) == 0x5594 + 0x38 + 0x30 + 0x11c, "COM's bytes");
	check(firmware::bytes_for(*parsed, firmware::Target::CP) == 0x5744 + 0x1c0 + 0x84 + 0xa8 + 0x19c, "CP's bytes");
	check(firmware::bytes_for(*parsed, firmware::Target::RV2P_PROGRAM_1) % 8 == 0
		&& firmware::bytes_for(*parsed, firmware::Target::RV2P_PROGRAM_2) % 8 == 0, "RV2P programs of whole instructions");
	bool rxp_starts_right = false;
	for (const auto &part : parsed->parts) {
		if (part.target == firmware::Target::RXP && part.kind == firmware::Kind::START) {
			rxp_starts_right = part.address == 0x08003210;
		}
	}
	check(rxp_starts_right, "RXP's start address");
	auto cut = file;
	cut.pop_back();
	check(!firmware::parse(cut).has_value(), "a cut file is refused");
}

void test_small_file()
{
	auto file = small_file();
	const auto parsed = firmware::parse(file);
	check(parsed.has_value() && parsed->parts.size() == 12 && parsed->notice == "abc", "a small file parses");
	if (parsed) {
		const auto &first = parsed->parts[0];
		check(first.contents.size() == 4 && first.contents[0] == std::byte{0x78}, "its first part's contents");
	}

	auto bad_magic = file;
	bad_magic[0] = std::byte{'X'};
	check(!firmware::parse(bad_magic).has_value(), "another magic is refused");

	auto extra = file;
	extra.push_back(std::byte{0});
	check(!firmware::parse(extra).has_value(), "bytes after the last part are refused");

	auto outside = file;
	outside[20 + 4 + 8 + 3] = std::byte{0};	// the first part's address' top byte: below the processors' view
	check(!firmware::parse(outside).has_value(), "an address outside the scratchpad is refused");

	auto no_start = file;
	no_start[20 + 4 + 20 + 4] = std::byte{2};	// RXP's start made zeros
	check(!firmware::parse(no_start).has_value(), "a processor without a start is refused");

	check(!firmware::parse({}).has_value(), "an empty file is refused");
}

} // namespace

int main(const int argc, char **argv)
{
	test_small_file();
	if (argc > 1) {
		test_real_file(argv[1]);
	} else {
		test_real_file("Output/tests/generated/bce.fw");
	}
	std::printf("bce_firmware: %d checks, %d failed\n", checks, failed);
	return failed;
}
