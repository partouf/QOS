// Host test of the reader of config files (Src/cpp/config/config_reader.cpp),
// of etc/display.conf (Src/modules/startup), and that nothing is wrong with
// the files in Src/: built with the host compiler (tools/tests/run.sh).
#include "display_settings.h"
#include "settings.h"
#include "settings_file.h"
#include "tcp/tcp_settings.h"

#include "qos/config_reader.h"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <string>
#include <string_view>

namespace {

using namespace std::literals;
using qos::config::Problem;
using qos::config::Reader;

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

void test_words()
{
	Reader file{"# a comment\n\n  one \t two#three\r\n \t\nlast"};
	check(file.next_line() && file.line() == 3 && file.word() == "one" && file.word() == "two" && file.word().empty()
		&& file.is_line_good(), "words: a line");
	check(file.next_line() && file.line() == 5 && file.word() == "last" && file.is_line_good(), "words: the last, without an end");
	check(!file.next_line() && !file.next_line() && file.problems().empty(), "words: the end");
	Reader nothing{""};
	check(!nothing.next_line(), "words: no text");
}

void test_numbers()
{
	using qos::config::number_in;
	check(number_in("0") == 0 && number_in("+5") == 5 && number_in("-5") == -5, "numbers: signs");
	for (const auto word : {"", "+", "-", "+-5", "--5", "++5", "5x", "x5", "0x5", "5.0", "99999999999999999999"}) {
		check(!number_in(word), word);
	}
	Reader wide{"a x"};
	check(wide.next_line() && wide.word() == "a" && wide.number(INT32_MIN, INT32_MAX) == 0
		&& wide.problems()[0].text == "a: 'x' is no number from -2147483648 to 2147483647", "numbers: the widest range named");
	Reader file{"a 4294967295 -3"};
	check(file.next_line() && file.word() == "a" && file.number(0u, 0xFFFFFFFFu) == 0xFFFFFFFFu && file.number(-3, 3) == -3
		&& file.is_line_good(), "numbers: the edges of a range");
}

void test_problems()
{
	Reader file{"a 5\nb maybe\nc\nd on off\ne 1 2\nf on"};
	while (file.next_line()) {
		const auto name = file.word();
		if (name == "a" || name == "e") {
			check(file.number(7, 9) == 0 && file.number(7, 9) == 0 && !file.is_line_good(), "problems: numbers");
		} else {
			const bool is_on = file.on_or_off();
			check(file.is_line_good() == (name == "f") && is_on == (name == "d" || name == "f"), "problems: on or off");
		}
	}
	file.refuse_line(3, "later");
	const Problem expected[] = {{1, "a: '5' is no number from 7 to 9"}, {2, "b: 'maybe' is none of: on off"},
		{3, "c: needs one of: on off"}, {3, "later"}, {4, "d: nothing comes after it, but 'off' does"},
		{5, "e: '1' is no number from 7 to 9"}};
	check(std::ranges::equal(file.problems(), expected), "problems: one a line, in order");
}

void test_display()
{
	using startup::display::Settings;
	const auto means = [](const std::string_view text, const Settings &settings, const std::size_t problems) {
		Reader file{text};
		check(startup::display::read_settings(file) == settings && file.problems().size() == problems, text);
	};
	means("", {}, 0);
	means("terminals picture\nsound hdmi\nvsync off\nsize 1024 600\n", {true, true, false, 1024, 600}, 0);
	means("terminals text\nsound jacks\nvsync on", {}, 0);
	means("vsync off\nvsync of\n", {.is_vsync_on = false}, 1);
	means("size 1024\nsize 0 5\nsize 5000 5\nsize 800 600 5\ncolour red\nsound\n", {}, 6);
}

std::string text_of(const char *path)
{
	std::ifstream file{path};
	return {std::istreambuf_iterator<char>{file}, {}};
}

void test_files()
{
	const auto is_good = [](const char *path, const auto read) {
		const auto text = text_of(path);
		Reader file{text};
		read(file);
		check(!text.empty() && file.problems().empty(), path);
	};
	is_good("Src/display.conf", [](Reader &file) {
		check(startup::display::read_settings(file) == startup::display::Settings{true, true, true, 1280, 768}, "files: display.conf");
	});
	is_good("Src/hotkeys.conf", [](Reader &file) { check(hotkeys::settings::read_hotkeys(file).size() == 6, "files: hotkeys.conf"); });
	is_good("Src/network.conf", [](Reader &file) { check(netstack::settings_file::read_entries(file).size() == 1, "files: network.conf"); });
	is_good("Src/tcp.conf", [](Reader &file) {
		check(netstack::tcp::read_settings(file) == netstack::tcp::TcpSettings{}, "files: tcp.conf has the defaults");
	});
}

} // namespace

int main()
{
	test_words();
	test_numbers();
	test_problems();
	test_display();
	test_files();
	std::printf("config: %d checks, %d failed\n", checks, failed);
	return failed;
}
