// etc/mounts.conf changed by mount --save and umount --save (Src/user/mount/mounts_file.h)
#include "mounts_file.h"

#include <cstdio>
#include <string_view>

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

} // namespace

int main()
{
	constexpr std::string_view FILE = "# data is this one\n\twork disk 5 partition 1 # big\n\ndata mbr 0x1 2\n";
	check(mounts_file::has(FILE, "work") && mounts_file::has(FILE, "data"), "the lines there");
	check(!mounts_file::has(FILE, "dat") && !mounts_file::has(FILE, "#") && !mounts_file::has("", "data"), "and no others");
	check(mounts_file::with("", "data", "mbr 0x1 2") == "data mbr 0x1 2\n", "into an empty file");
	check(mounts_file::with("work disk 5 partition 1", "data", "x") == "work disk 5 partition 1\ndata x\n", "after a last line without its end");
	check(mounts_file::with(FILE, "work", "guid A") == "# data is this one\nwork guid A\n\ndata mbr 0x1 2\n", "in the old line's place");
	check(mounts_file::with("a 1\na 2\n", "a", "3") == "a 3\n", "one line for a name");
	check(mounts_file::without(FILE, "data") == "# data is this one\n\twork disk 5 partition 1 # big\n\n", "a line taken out");
	check(mounts_file::without(FILE, "none") == FILE, "none to take out");
	std::printf("mounts_file: %d checks, %d failed\n", checks, failures);
	return failures;
}
