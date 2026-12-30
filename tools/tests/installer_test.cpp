// The installer's layout of a disk and its sector 0 (Src/user/installer)
#include "layout.h"
#include "mbr_sector.h"
#include "network_text.h"

#include <array>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

namespace layout = installer::layout;
namespace mbr_sector = installer::mbr_sector;

namespace {

int checks = 0;
int failures = 0;

void check(const bool passed, const char *const what)
{
	++checks;
	if (!passed) {
		++failures;
		std::printf("FAILED: %s\n", what);
	}
}

layout::Volume volume(const std::uint64_t megabytes)
{
	return {megabytes * layout::SECTORS_PER_MB, layout::FileSystem::EXT4, "data"};
}

} // namespace

int main()
{
	constexpr std::uint64_t GB = 1024 * layout::SECTORS_PER_MB;
	check(layout::sectors_in("200G") == 200 * GB && layout::sectors_in("64m") == 64 * layout::SECTORS_PER_MB
		&& layout::sectors_in("1T") == 1024 * GB && layout::sectors_in("rest") == 0u, "sizes");
	for (const auto *const wrong : {"", "0G", "G", "200", "200GB", "-1G", "1.5G", "99999999999999999999G", "18014398509481984T", "5 G"}) {
		check(!layout::sectors_in(wrong), wrong);
	}
	check(layout::size_text(0) == "rest" && layout::size_text(200 * GB) == "200G" && layout::size_text(GB) == "1024M", "sizes in words");

	const std::vector one{volume(0)};
	const auto simple = layout::entries_of(one, 300 * layout::SECTORS_PER_MB + 7);
	check(simple && simple->size() == 2 && (*simple)[0].type == 0x7F && (*simple)[0].is_active && (*simple)[0].first_sector == 1
		&& (*simple)[0].sectors == 65535, "QOS's own partition");
	check(simple && (*simple)[1].first_sector == 128 * 2048 && (*simple)[1].sectors == 172 * 2048 + 7 && (*simple)[1].type == 0x83
		&& !(*simple)[1].is_active, "the rest of the disk");
	const std::vector three{volume(100), volume(200), volume(0)};
	const auto split = layout::entries_of(three, 10 * GB);
	check(split && split->size() == 4 && (*split)[2].first_sector == 228 * 2048 && (*split)[3].first_sector == 428 * 2048
		&& (*split)[3].first_sector + std::uint64_t{(*split)[3].sectors} == 10 * GB, "three, one after the other");
	const auto huge = layout::entries_of(one, 6000 * GB);
	check(huge && (*huge)[1].first_sector + std::uint64_t{(*huge)[1].sectors} == 0xFFFFFFFF, "a disk of 6TB: up to fs's reach");
	check(!layout::entries_of(one, 191 * layout::SECTORS_PER_MB) && layout::entries_of(one, 192 * layout::SECTORS_PER_MB), "the smallest disk");
	check(!layout::entries_of(std::vector{volume(0), volume(100)}, 10 * GB), "the rest has to be the last");
	check(!layout::entries_of(std::vector{volume(100), volume(10 * 1024)}, 10 * GB) && !layout::entries_of(std::vector{volume(63)}, 10 * GB),
		"too big, too small");
	check(!layout::entries_of(std::vector{volume(100), volume(100), volume(100), volume(0)}, 10 * GB), "four entries at most");
	check(!layout::entries_of(one, 0) && !layout::entries_of(one, 1), "no disk to speak of");

	std::array<char, mbr_sector::SIZE> sector;
	sector.fill('\x90');
	mbr_sector::put_table(sector, 0xA61828EF, *split);
	const auto byte = [&](const std::size_t at) { return static_cast<std::uint8_t>(sector[at]); };
	check(byte(0) == 0x90 && byte(439) == 0x90 && byte(440) == 0xEF && byte(443) == 0xA6 && byte(444) == 0 && byte(445) == 0, "the code and the signature");
	check(byte(446) == 0x80 && byte(447) == 0xFE && byte(448) == 0xFF && byte(450) == 0x7F && byte(451) == 0xFE && byte(454) == 1
		&& byte(458) == 0xFF && byte(459) == 0xFF && byte(460) == 0, "entry 1");
	check(byte(462) == 0 && byte(466) == 0x83 && byte(472) == 0x04 && byte(510) == 0x55 && byte(511) == 0xAA, "entry 2 and the mark");
	check(mbr_sector::signature_of(sector) == 0xA61828EF && mbr_sector::is_boot_sector(sector), "read again");
	mbr_sector::put_table(sector, 1, *simple);
	check(byte(478) == 0 && byte(482) == 0 && byte(498) == 0, "unused entries empty");

	check(layout::is_mount_name("data") && layout::is_mount_name("My-files_2") && !layout::is_mount_name("") && !layout::is_mount_name("a/b")
		&& !layout::is_mount_name("sixteen-letters-") && !layout::is_mount_name("a b"), "mount names");
	check(layout::is_user_name("anna") && layout::is_user_name("_x-9") && !layout::is_user_name("9a") && !layout::is_user_name("Anna")
		&& !layout::is_user_name("ninechars") && !layout::is_user_name("root") && !layout::is_user_name("a:b"), "user names");
	namespace network_text = installer::network_text;
	const auto home = network_text::address_in("192.168.1.20/24");
	check(home && home->prefix_length == 24 && network_text::text_of(home->address) == "192.168.1.20", "an address");
	check(home && network_text::text_of(network_text::first_of(*home)) == "192.168.1.1"
		&& network_text::is_on_network(*home, {192, 168, 1, 254}) && !network_text::is_on_network(*home, {192, 168, 2, 1}), "its network");
	const auto small = network_text::address_in("203.0.113.6/30");
	check(small && network_text::text_of(network_text::first_of(*small)) == "203.0.113.5", "a small network");
	for (const auto *const wrong : {"", "192.168.1.20", "192.168.1.20/", "192.168.1.20/0", "192.168.1.20/31", "192.168.1.20/33", "192.168.1.20/24x",
		"192.168.1.0/24", "192.168.1.255/24", "127.0.0.1/8", "0.0.0.5/8", "224.0.0.5/24", "192.168.1/24", "192.168.1.256/24", "/24",
		"192.168.1.20/-1", "192.168.1.20/4294967320"}) {
		check(!network_text::address_in(wrong), wrong);
	}
	const network_text::Settings settings{"bce", 1, *home, {192, 168, 1, 1}, {9, 9, 9, 9}};
	check(network_text::network_conf(settings).contains("\nbce 1 192.168.1.20/24 gateway 192.168.1.1\n")
		&& network_text::network_conf(settings).contains("\nloopback 0 127.0.0.1/8\n")
		&& network_text::resolv_conf(settings) == "nameserver 9.9.9.9\n", "the files");
	std::printf("installer: %d checks, %d failed\n", checks, failures);
	return failures == 0 ? 0 : 1;
}
