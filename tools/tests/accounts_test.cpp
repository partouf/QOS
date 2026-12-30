// Host test of the users and groups (Src/modules/userenv/accounts): the
// module's file unchanged (tools/tests/run.sh).
#include "accounts/accounts.h"
#include "accounts/homes.h"

#include <cstdint>
#include <cstdio>
#include <string>
#include <string_view>
#include <vector>

namespace {

using userenv::AccountChange;
using userenv::NO_CLEARANCE;
using userenv::NO_ID;
using userenv::UserText;
using userenv::accounts::Accounts;
using userenv::accounts::Texts;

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

void has(const Accounts &accounts, const Texts &expected, const std::string_view what)
{
	const auto texts = accounts.texts();
	check(texts.users == expected.users && texts.groups == expected.groups && texts.clearances == expected.clearances, what);
	if (texts.users != expected.users || texts.groups != expected.groups || texts.clearances != expected.clearances) {
		std::printf("%s--\n%s--\n%s", texts.users.c_str(), texts.groups.c_str(), texts.clearances.c_str());
	}
}

const std::string ROOT = "root:x:0:0:root:/:/bin/sh\nnobody:x:65534:65534:nobody:/:\n";
const std::string ROOT_GROUPS = "root:x:0:\nnogroup:x:65534:\n";

} // namespace

int main()
{
	const Texts start{ROOT, ROOT_GROUPS, "# a comment\n"};
	Accounts accounts{start};
	has(accounts, start, "unchanged");
	check(accounts.add_user("ann", NO_ID, NO_ID, "/data/home") == AccountChange::DONE, "add ann");
	check(accounts.add_user("ann", NO_ID, NO_ID, "/data/home") == AccountChange::EXISTS, "ann twice");
	check(accounts.add_user("bob", 1000, NO_ID, "/data/home") == AccountChange::EXISTS, "a uid twice");
	check(accounts.add_user("bob", NO_ID, 77, "/data/home") == AccountChange::NO_SUCH_GROUP, "no such default group");
	for (const std::string_view name : {"", "1a", "a:b", "a b", "a,b", "-a", "a\nb", "a/b"}) {
		check(accounts.add_user(name, NO_ID, NO_ID, "/data/home") == AccountChange::INVALID, "a bad name");
	}
	check(accounts.add_group("admin", 100) == AccountChange::DONE, "add admin");
	check(accounts.add_user("bob", NO_ID, 100, "/data/home") == AccountChange::DONE, "bob in admin");
	check(accounts.add_member(100, 1000) == AccountChange::DONE && accounts.add_member(100, 1000) == AccountChange::DONE, "ann in admin");
	check(accounts.add_member(0, 1000) == AccountChange::ONLY_ROOT && accounts.set_user_group(1000, 0) == AccountChange::ONLY_ROOT
		&& accounts.add_user("eve", 7, 0, "/data/home") == AccountChange::ONLY_ROOT && accounts.add_user("eve", NO_ID, 0, "/data/home") == AccountChange::ONLY_ROOT
		&& accounts.add_member(0, 0) == AccountChange::DONE && accounts.remove_member(0, 0) == AccountChange::DONE, "gid 0 is only root's");
	check(decltype(accounts){{"root:x:0:0::/:\nann:x:1000:1000::/:\n", "root:x:0:ann\nann:x:1000:\n", ""}}.groups_of(
		*accounts.user("ann")) == std::vector<std::uint32_t>{1000}, "gid 0 written into the file by hand");
	check(accounts.set_clearance(100, 3) == AccountChange::INVALID, "a clearance only sudo gives");
	check(accounts.set_clearance(100, 6) == AccountChange::DONE && accounts.set_clearance(1000, 4) == AccountChange::DONE, "links");
	check(accounts.set_clearance(100, 10) == AccountChange::INVALID, "a clearance above 9");
	check(accounts.set_clearance(5, 3) == AccountChange::NO_SUCH_GROUP, "a link of no group");
	has(accounts, {ROOT + "ann:x:1000:1000::/data/home/ann:/bin/sh\nbob:x:1001:100::/data/home/bob:/bin/sh\n",
		ROOT_GROUPS + "ann:x:1000:\nadmin:x:100:ann\n", "# a comment\n100 6\t# admin\n1000 4\t# ann\n"}, "ann, bob, admin");
	check(accounts.groups_of(*accounts.user("ann")) == std::vector<std::uint32_t>{1000, 100}, "ann's groups");
	check(accounts.groups_of(*accounts.user("bob")) == std::vector<std::uint32_t>{100}, "bob's groups");
	check(accounts.clearance(100) == 6u && !accounts.clearance(0), "clearances");
	check(accounts.clearance_at_login(*accounts.user("ann")) == 4u && accounts.clearance_at_login(*accounts.user("bob")) == 6u
		&& accounts.clearance_at_login(*accounts.user("nobody")) == 5u, "at login: the default group's, else 5");
	const decltype(accounts) by_hand{{"root:x:0:0::/:\neve:x:7:0::/:\nbob:x:8:9::/:\n", "root:x:0:\nadmin:x:9:\n", "0 3\n9 3\n"}};
	check(!by_hand.clearance_at_login(*by_hand.user("root")) && !by_hand.clearance_at_login(*by_hand.user("eve"))
		&& by_hand.clearance_at_login(*by_hand.user("bob")) == 4u, "no login as root, no less than 4 for anyone");
	check(accounts.user_at(2)->name == "ann" && accounts.user_at(4) == nullptr, "by place");

	check(accounts.set_user_text(1000, UserText::NAME, "bob") == AccountChange::EXISTS, "a name in use");
	check(accounts.set_user_text(1000, UserText::NAME, "anna") == AccountChange::DONE, "renamed");
	check(accounts.set_user_text(1000, UserText::SHELL, "bin/sh") == AccountChange::INVALID, "a shell without /");
	check(accounts.set_user_text(1000, UserText::SHELL, "/bin/sh\nx:x:0:0:::") == AccountChange::INVALID, "a line put in");
	check(accounts.set_user_text(1000, UserText::FULL_NAME, "Anna: x") == AccountChange::INVALID, "a field put in");
	check(accounts.set_user_text(1000, UserText::FULL_NAME, "Anna B") == AccountChange::DONE, "full name");
	check(accounts.set_user_text(1000, UserText::PASSWORD, "") == AccountChange::INVALID, "an empty password field");
	check(accounts.set_user_text(1000, UserText::PASSWORD, "$argon2id$v=19$m=8,t=1,p=1$a$b") == AccountChange::DONE
		&& accounts.texts().users.contains("\nanna:$argon2id$v=19$m=8,t=1,p=1$a$b:1000:1000:Anna B:"), "a password");
	check(accounts.group(100)->members == std::vector<std::string>{"anna"}, "renamed in the groups");
	check(accounts.remove_group(100) == AccountChange::IN_USE, "bob's default group");
	check(accounts.rename_group(1000, "anna") == AccountChange::DONE, "group renamed");
	check(accounts.set_clearance(100, 5) == AccountChange::DONE, "another clearance");
	check(accounts.remove_user(0) == AccountChange::IN_USE, "root stays");
	check(accounts.remove_user(1000) == AccountChange::DONE, "anna removed");
	has(accounts, {ROOT + "bob:x:1001:100::/data/home/bob:/bin/sh\n", ROOT_GROUPS + "admin:x:100:\n",
		"# a comment\n100 5\t# admin\n"}, "anna gone, with her group and its clearance");
	check(accounts.set_user_group(1001, 65534) == AccountChange::DONE && accounts.remove_group(100) == AccountChange::DONE, "admin removed");
	check(accounts.set_clearance(0, NO_CLEARANCE) == AccountChange::DONE, "no link to take away");
	check(!accounts.clearance(100), "its clearance too");

	// What isn't an entry stays, and counts for nothing
	const Texts odd{"\nx:y\nbig:x:4294967295:0:::\nneg:x:-1:0:::\nann:x:1000:1000::/:/bin/sh\r", "ann:x:1000:,bob,,\n",
		"1000 4 5\n1000 12\n1000\t 6 # six\n2000 3\n"};
	Accounts strange{odd};
	check(strange.user_at(0)->name == "ann" && strange.user_at(1) == nullptr, "one entry");
	check(strange.clearance(1000) == 6u, "the good line");
	check(strange.add_group("late", 2000) == AccountChange::DONE && !strange.clearance(2000), "an old line isn't inherited");
	check(strange.add_user("carl", 60000, NO_ID, "/data/home") == AccountChange::DONE && strange.add_user("dora", NO_ID, NO_ID, "/data/home") == AccountChange::DONE
		&& strange.user("dora")->uid == 1001, "the next uid");
	check(strange.texts().users.starts_with("\nx:y\nbig:x:4294967295:0:::\nneg:x:-1:0:::\nann:"), "the odd lines");

	namespace homes = userenv::home_places;
	check(homes::place_in("") == "/data/home" && homes::place_in("# /x\n\n") == "/data/home", "homes: none given");
	check(homes::place_in("# old\n  /work/home\t # new\r\n/other\n") == "/work/home" && homes::place_in("/h") == "/h", "homes: the first line");
	check(homes::place_in("work/home\n") == "/data/home" && homes::place_in("/work/\n") == "/data/home", "homes: not a place");
	check(!homes::is_place("/") && !homes::is_place("") && !homes::is_place("/a:b") && !homes::is_place("/a\nb"), "homes: refused");
	check(homes::place_in(homes::text_for("/work/home")) == "/work/home", "homes: written and read");
	Accounts moved{start};
	check(moved.add_user("ann", NO_ID, NO_ID, "/work/home") == AccountChange::DONE && moved.user("ann")->home == "/work/home/ann", "homes: a user's");

	std::printf("accounts: %d checks, %d failed\n", checks, failed);
	return failed == 0 ? 0 : 1;
}
