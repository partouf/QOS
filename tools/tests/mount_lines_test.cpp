// Host test of the lines of etc/mounts.conf and sbin/mount (Src/modules/fs/mount_lines.cpp):
// built with the host compiler, the module's file unchanged (tools/tests/run.sh).
#include "mount_lines.h"

#include "qos/config_reader.h"

#include <cstdio>
#include <optional>
#include <string_view>

namespace mount_lines_test {

int checks = 0;
int failed = 0;

void check(const bool ok, const std::string_view what)
{
	++checks;
	if (!ok) {
		++failed;
		std::printf("FAILED: %.*s\n", static_cast<int>(what.size()), what.data());
	}
}

std::optional<fs::mount_lines::Request> read(const std::string_view text, std::size_t &problems)
{
	qos::config::Reader line{text};
	if (!line.next_line()) {
		problems = 1;
		return std::nullopt;
	}
	const auto request = fs::mount_lines::request_of(line);
	problems = line.problems().size();
	return request;
}

// text is good, and written again as written
void reads_as(const std::string_view text, const std::string_view point, const std::string_view id, const bool is_read_only)
{
	std::size_t problems = 0;
	const auto request = read(text, problems);
	check(request && problems == 0 && request->point == point && fs::mount_lines::text_of(request->partition) == id
		&& request->is_read_only == is_read_only, text);
}

void is_wrong(const std::string_view text)
{
	std::size_t problems = 0;
	const auto request = read(text, problems);
	check(!request && problems == 1, text);
}

} // namespace mount_lines_test

int main()
{
	namespace test = mount_lines_test;
	namespace lines = fs::mount_lines;
	test::reads_as("backup guid 0FC63DAF-8483-4772-8E79-3D69D8477DE4", "backup", "guid 0FC63DAF-8483-4772-8E79-3D69D8477DE4", false);
	test::reads_as("  backup guid 0fc63daf-8483-4772-8e79-3d69d8477de4 read-only # lower case\r\n", "backup",
		"guid 0FC63DAF-8483-4772-8E79-3D69D8477DE4", true);
	test::reads_as("photos mbr 0x2C6709B7 2", "photos", "mbr 0x2C6709B7 2", false);
	test::reads_as("photos mbr 2c6709b7 5 read-only", "photos", "mbr 0x2C6709B7 5", true);
	test::reads_as("Scratch_2 disk 1 partition 2", "Scratch_2", "disk 1 partition 2", false);
	test::reads_as("a-b disk 0 partition 1 read-only", "a-b", "disk 0 partition 1", true);

	// The GUID's bytes as on disk: the first three groups little endian
	std::size_t problems = 0;
	const auto request = test::read("x guid 00112233-4455-6677-8899-AABBCCDDEEFF", problems);
	const std::uint8_t on_disk[16] = {0x33, 0x22, 0x11, 0x00, 0x55, 0x44, 0x77, 0x66, 0x88, 0x99, 0xAA, 0xBB, 0xCC, 0xDD, 0xEE, 0xFF};
	bool is_same = request.has_value();
	for (std::uint32_t i = 0; is_same && i < 16; ++i) {
		is_same = request->partition.guid[i] == on_disk[i];
	}
	test::check(is_same, "GUID bytes in disk order");

	for (const auto line : {"backup", "backup guid", "backup guid 0FC63DAF-8483-4772-8E79-3D69D8477DE", "backup guid 0FC63DAF84834772-8E79-3D69D8477DE4X",
			"backup guid 0FC63DAF-8483-4772-8E79-3D69D8477DEG", "backup mbr 0x2C6709B7", "backup mbr 0x 1", "backup mbr 0x123456789 1",
			"backup mbr 0x2C6709B7 0", "backup mbr 0x2C6709B7 two", "backup disk 1 2", "backup disk 1 partition",
			"backup disk one partition 2", "backup disk 1 part 2", "backup uuid 0FC63DAF-8483-4772-8E79-3D69D8477DE4",
			"backup disk 1 partition 2 readonly", "backup disk 1 partition 2 read-only now", "data disk 1 partition 2",
			"BIN disk 1 partition 2", "tmp disk 1 partition 2", "a/b disk 1 partition 2", "a.b disk 1 partition 2",
			"sixteen_letters_ disk 1 partition 2"}) {
		test::is_wrong(line);
	}
	test::check(lines::is_good_name("fifteen_letters"), "15 letters");
	test::check(!lines::is_good_name(""), "empty name");
	test::check(lines::is_reserved("Streams") && lines::is_reserved("proc") && !lines::is_reserved("backup"), "reserved names");
	std::printf("mount_lines: %d checks, %d failed\n", test::checks, test::failed);
	return test::failed;
}
