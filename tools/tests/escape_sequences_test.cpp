// channels' escape sequence parser (Src/modules/channels/escape_sequences.cpp):
// text through, the cursor moves and erases with their parameters and
// defaults, colours and private modes swallowed, a sequence split across
// feeds, and what FTXUI writes to redraw in place.
#include "../../Src/modules/channels/escape_sequences.h"

#include <cstdio>
#include <string>
#include <string_view>
#include <vector>

namespace escape_sequences_test::detail {

namespace sequences = channels::escape_sequences;

int checks = 0;
int failures = 0;

void check(const char *name, const bool passed)
{
	++checks;
	if (!passed) {
		++failures;
		std::printf("FAIL %s\n", name);
	}
}

// Every action that isn't PENDING, for text
std::vector<sequences::Action> actions_of(sequences::Parser &parser, const std::string_view text)
{
	std::vector<sequences::Action> actions;
	for (const char c : text) {
		const auto action = parser.feed(c);
		if (action.kind != sequences::Kind::PENDING) {
			actions.push_back(action);
		}
	}
	return actions;
}

bool is(const sequences::Action &action, const sequences::Kind kind, const std::uint32_t first = 0, const std::uint32_t second = 0)
{
	return action.kind == kind && action.first == first && action.second == second;
}

std::string text_of(const std::vector<sequences::Action> &actions)
{
	std::string text;
	for (const auto &action : actions) {
		if (action.kind == sequences::Kind::TEXT) {
			text += action.character;
		}
	}
	return text;
}

void run()
{
	sequences::Parser parser;
	auto actions = actions_of(parser, "plain\r\n");
	check("text and control characters come through", text_of(actions) == "plain\r\n" && actions.size() == 7);

	actions = actions_of(parser, "\x1b[23A");
	check("CSI 23 A: up 23", actions.size() == 1 && is(actions[0], sequences::Kind::CURSOR_UP, 23));
	actions = actions_of(parser, "\x1b[A\x1b[0B\x1b[5C\x1b[D");
	check("missing or 0 counts as 1 for moves", actions.size() == 4 && is(actions[0], sequences::Kind::CURSOR_UP, 1)
		&& is(actions[1], sequences::Kind::CURSOR_DOWN, 1) && is(actions[2], sequences::Kind::CURSOR_FORWARD, 5)
		&& is(actions[3], sequences::Kind::CURSOR_BACK, 1));
	actions = actions_of(parser, "\x1b[H\x1b[12;40H\x1b[;7f");
	check("CSI H: position, defaults 1", actions.size() == 3 && is(actions[0], sequences::Kind::CURSOR_POSITION, 1, 1)
		&& is(actions[1], sequences::Kind::CURSOR_POSITION, 12, 40) && is(actions[2], sequences::Kind::CURSOR_POSITION, 1, 7));
	actions = actions_of(parser, "\x1b[K\x1b[2K\x1b[J\x1b[2J");
	check("erases with their modes", actions.size() == 4 && is(actions[0], sequences::Kind::ERASE_IN_LINE, 0)
		&& is(actions[1], sequences::Kind::ERASE_IN_LINE, 2) && is(actions[2], sequences::Kind::ERASE_IN_DISPLAY, 0)
		&& is(actions[3], sequences::Kind::ERASE_IN_DISPLAY, 2));

	actions = actions_of(parser, "a\x1b[1;31mred\x1b[0mb\x1b[38;2;10;20;30mc");
	check("colours swallowed, text kept", text_of(actions) == "aredbc");
	actions = actions_of(parser, "\x1b[?25l\x1b[?25h\x1b[?1049h\x1b[?2004l\x1b[25lx");
	check("the cursor hidden and shown, other private modes swallowed", actions.size() == 6
		&& actions[0].kind == sequences::Kind::CURSOR_HIDE && actions[1].kind == sequences::Kind::CURSOR_SHOW
		&& actions[2].kind == sequences::Kind::IGNORED && actions[3].kind == sequences::Kind::IGNORED
		&& actions[4].kind == sequences::Kind::IGNORED && text_of(actions) == "x");
	actions = actions_of(parser, "\x1b" "7y\x1b" "8");
	check("two-byte sequences swallowed", text_of(actions) == "y");

	sequences::Parser split;
	auto first = actions_of(split, "ab\x1b[1");
	auto second = actions_of(split, "2Acd");
	check("a sequence split across writes", text_of(first) == "ab" && second.size() == 3
		&& is(second[0], sequences::Kind::CURSOR_UP, 12) && text_of(second) == "cd");

	actions = actions_of(parser, "\x1b[99999999A");
	check("huge parameters capped", actions.size() == 1 && is(actions[0], sequences::Kind::CURSOR_UP, 9999));

	// FTXUI: \r, cursor up (rows - 1), then the frame with "\r\n" between rows
	actions = actions_of(parser, "\r\x1b[2A\x1b[1mtop\x1b[22m\r\nmid\r\nend\x1b[0m");
	check("FTXUI's redraw", actions.size() >= 2 && actions[0].kind == sequences::Kind::TEXT && actions[0].character == '\r'
		&& is(actions[1], sequences::Kind::CURSOR_UP, 2) && text_of(actions) == "\rtop\r\nmid\r\nend");
}

} // namespace escape_sequences_test::detail

int main()
{
	escape_sequences_test::detail::run();
	std::printf("escape_sequences: %d checks, %d failed\n", escape_sequences_test::detail::checks,
		escape_sequences_test::detail::failures);
	return escape_sequences_test::detail::failures;
}
