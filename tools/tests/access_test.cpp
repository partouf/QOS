// Who may do what on ext4 (Src/modules/fs/ext4/ext4_access.h), and chmod's
// modes (Src/user/chmod/mode.h)
#include "ext4/ext4_access.h"
#include "mode.h"

#include <cstdint>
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

fs::ext4::Inode inode(const fs::ext4::FileKind kind, const std::uint32_t mode, const std::uint32_t user, const std::uint32_t group)
{
	fs::ext4::Inode result{};
	result.mode = static_cast<std::uint16_t>(static_cast<std::uint32_t>(kind) << 12 | mode);
	result.set_user(user);
	result.set_group(group);
	return result;
}

std::uint32_t changed(const std::string_view text, const std::uint32_t old, const bool is_directory = false, const bool keeps_one_flag = false)
{
	const auto mode = chmod::mode::parse(text);
	return mode ? chmod::mode::applied(*mode, old, is_directory, keeps_one_flag) : 0xFFFFFFFF;
}

} // namespace

int main()
{
	namespace ext4 = fs::ext4;
	using enum fs::ext4::FileKind;
	const ext4::Asker ann{false, 1000, 1000, {70000}};
	const ext4::Asker bob{false, 1001, 1001, {}};
	const ext4::Asker root{false, 0, 0, {}};
	const ext4::Asker administrator{true, 1002, 1002, {}};

	const auto file = inode(REGULAR, 0640, 1000, 70000);
	check(allows(file, ann, ext4::MAY_READ | ext4::MAY_WRITE) && !allows(file, ann, ext4::MAY_EXECUTE), "the owner");
	check(!allows(file, bob, ext4::MAY_READ), "others");
	check(!allows(file, root, ext4::MAY_READ) && !allows_contents(file, root, ext4::MAY_READ), "uid 0 alone gives nothing");
	check(allows(file, administrator, ext4::MAY_READ | ext4::MAY_WRITE), "past all");
	check(!allows(file, administrator, ext4::MAY_EXECUTE), "past all, but nobody runs it");
	const auto groups = inode(REGULAR, 0640, 1001, 70000);
	check(allows(groups, ann, ext4::MAY_READ) && !allows(groups, ann, ext4::MAY_READ | ext4::MAY_WRITE), "a further group, above 65535");
	const auto odd = inode(REGULAR, 0077, 1000, 1000);
	check(!allows(odd, ann, ext4::MAY_READ), "the owner isn't one of the others");
	check(allows(inode(REGULAR, 0705, 1, 1000), bob, ext4::MAY_READ) && !allows(inode(REGULAR, 0705, 1, 1000), ann, ext4::MAY_READ), "nor is the group");
	const auto read_only = inode(REGULAR, 0444, 1000, 1000);
	check(!allows(read_only, ann, ext4::MAY_WRITE) && allows_contents(read_only, ann, ext4::MAY_WRITE)
		&& !allows_contents(read_only, bob, ext4::MAY_WRITE), "contents: the owner always");
	const auto temporary = inode(DIRECTORY, 01777, 0, 0);
	const auto anns = inode(REGULAR, 0666, 1000, 1000);
	check(allows_removal(temporary, anns, ann) && !allows_removal(temporary, anns, bob) && allows_removal(temporary, anns, administrator), "sticky");
	check(allows_removal(inode(DIRECTORY, 0777, 0, 0), anns, bob), "not sticky");
	check(allows(inode(DIRECTORY, 0700, 1000, 1000), administrator, ext4::MAY_EXECUTE), "past all: through a directory");

	check(changed("600", 0755) == 0600 && changed("1777", 0) == 01777, "octal");
	check(changed("755", 02700, true) == 02755 && changed("0755", 02700, true) == 0755 && changed("755", 02700) == 0755, "octal and set-group");
	check(changed("go-rwx", 0755) == 0700 && changed("u+x,go=r", 0600) == 0744, "clauses");
	check(changed("+x", 0644) == 0755 && changed("+w", 0444) == 0644 && changed("a+w", 0444) == 0666, "without who");
	check(changed("a+X", 0644) == 0644 && changed("a+X", 0744) == 0755 && changed("a+X", 0600, true) == 0711, "X");
	check(changed("u+s,g+s,+t", 0755) == 07755 && changed("u-s", 04755) == 0755, "s and t");
	check(changed("u=rwx,g=,o=", 0644) == 0700, "nothing left");
	check((changed("u-x", 0111, false, true) & 0111) == 0 && (changed("u+x", 0, false, true) & 0111) != 0
		&& (changed("644", 0111, false, true) & 0111) == 0 && (changed("+w", 0111, false, true) & 0111) != 0, "one flag");
	check(!chmod::mode::parse("888") && !chmod::mode::parse("u") && !chmod::mode::parse("+q") && !chmod::mode::parse("u+x,") && !chmod::mode::parse("07777"), "refused");

	std::printf("access: %d checks, %d failed\n", checks, failures);
	return failures;
}
