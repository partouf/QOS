// Host test of ftasklist's keys (Src/user/ftasklist/keys.h; tools/tests/run.sh)
#include "keys.h"

#include <cstdio>
#include <string_view>
#include <vector>

namespace {

namespace keys = ftasklist::keys;
using keys::Key;
using keys::Kind;

int checks = 0;
int failed = 0;

void check(const char *what, const std::vector<std::string_view> &pieces, const std::vector<Key> &expected)
{
	++checks;
	keys::Reader reader;
	std::vector<Key> found;
	for (const auto piece : pieces) {
		reader.add(piece);
		while (const auto key = reader.next()) {
			found.push_back(*key);
		}
	}
	if (const auto key = reader.give_up_waiting()) {
		found.push_back(*key);
	}
	if (found != expected) {
		++failed;
		std::printf("FAILED: %s\n", what);
	}
}

} // namespace

int main()
{
	check("nothing", {}, {});
	check("letters", {"qk"}, {{Kind::CHARACTER, 'q'}, {Kind::CHARACTER, 'k'}});
	check("arrows", {"\x1b[A\x1b[B\x1bOA"}, {{Kind::UP}, {Kind::DOWN}, {Kind::UP}});
	check("numbers", {"\x1b[5~\x1b[6~\x1b[20~\x1b[1~\x1b[4~"}, {{Kind::PAGE_UP}, {Kind::PAGE_DOWN}, {Kind::F9}, {Kind::HOME}, {Kind::END}});
	check("home and end", {"\x1b[H\x1b[F"}, {{Kind::HOME}, {Kind::END}});
	check("with modifiers", {"\x1b[1;5A\x1b[20;2~"}, {{Kind::UP}, {Kind::F9}});
	check("in pieces", {"\x1b", "[", "2", "0", "~q"}, {{Kind::F9}, {Kind::CHARACTER, 'q'}});
	check("escape alone", {"\x1b"}, {{Kind::ESCAPE}});
	check("escape twice", {"\x1b\x1b"}, {{Kind::ESCAPE}, {Kind::ESCAPE}});
	check("escape, then an arrow", {"\x1b\x1b[A"}, {{Kind::ESCAPE}, {Kind::UP}});
	check("broken off", {"\x1b[2"}, {});
	check("others skipped", {"\x1b[C\x1b[15~\x1bxn"}, {{Kind::CHARACTER, 'n'}});
	std::printf("ftasklist_keys: %d checks, %d failed\n", checks, failed);
	return failed == 0 ? 0 : 1;
}
