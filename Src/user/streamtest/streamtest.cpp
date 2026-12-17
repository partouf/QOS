// streamtest: streams between programs (fs::STREAMS, Docs/FsLayers.md): the
// buffer, then two programs at once, each started from this file with a
// word that says what it does. Prints each check; the exit code is the
// number that failed.
//   make [CRASH]   writes BYTES numbered bytes (then faults)
//   check          reads to the end: 1 if they are the same and all there
//   endless        writes for good
//   ignore         the same with SIGPIPE ignored: 5 once write says EPIPE
//   few            reads ten bytes and ends
//   nothing        ends
//   leave          makes a stream and ends
#include "qos/modules/channels.h"
#include "qos/modules/fs.h"
#include "qos/modules/memory.h"
#include "qos/runtime/print.h"
#include "qos/runtime/program.h"
#include "qos/runtime/programs.h"
#include "qos/runtime/stream.h"

#include <algorithm>
#include <cerrno>
#include <csignal>
#include <cstdint>
#include <span>
#include <string_view>
#include <unistd.h>
#include <vector>

namespace streamtest::detail {

using namespace std::literals;

constexpr auto PATH = "streams/test"sv;
constexpr auto SECOND = "streams/test2"sv;
constexpr std::uint32_t BYTES = 1000000;	// many times round the ring
constexpr std::uint32_t FAULT = 139;
constexpr std::uint32_t BROKEN_PIPE = 141;

std::uint32_t failed;

void check(const std::string_view what, const bool ok)
{
	failed += ok ? 0 : 1;
	qos::runtime::println("streamtest: {} {}", what, ok ? "ok" : "FAILED");
	qos::runtime::stream::out().flush();
}

constexpr char byte_at(const std::uint32_t at) { return static_cast<char>(at * 7 + at / 251); }

std::uint32_t start(const std::string_view what, const qos::runtime::Streams &streams)
{
	const std::string_view arguments[] = {what};
	const auto program = qos::runtime::run("data/test/streamtest", arguments, qos::run::Sharing::ALLOWED, streams);
	return program ? *program : 0;
}

std::uint32_t exit_code_of(const std::uint32_t program)
{
	constexpr std::uint32_t MOST_RESTS = 4000;	// 2 s
	for (std::uint32_t rests = 0; program != 0 && rests < MOST_RESTS; ++rests) {
		const auto state = qos::runtime::status(program);
		if (state.status != qos::run::Status::RUNNING) {
			return state.exit_code;
		}
		qos::runtime::rest(500);
	}
	return 0xFFFFFFFF;
}

// "writer | reader": whether they ended with these codes
bool ends(const std::string_view writer, const std::string_view reader, const std::uint32_t writers_code,
	const std::uint32_t readers_code)
{
	if (!fs::create(PATH)) {
		return false;
	}
	const auto first = start(writer, {.out = PATH});
	const auto second = start(reader, {.in = PATH});
	const bool is_removed = fs::remove(PATH);
	const auto first_code = exit_code_of(first);
	const auto second_code = exit_code_of(second);
	if (first_code != writers_code || second_code != readers_code) {
		qos::runtime::println("streamtest: {} {}, {} {}", writer, first_code, reader, second_code);
	}
	static_cast<void>(channels::available(channels::IN));	// any call to channels gives back the ends of programs that ended
	return is_removed && first_code == writers_code && second_code == readers_code && !fs::exists(PATH);
}

int make(const bool then_fault)
{
	std::vector<char> bytes(BYTES);
	for (std::uint32_t at = 0; at < BYTES; ++at) {
		bytes[at] = byte_at(at);
	}
	std::uint32_t size = 1;	// pieces of all sizes
	for (std::uint32_t at = 0; at < BYTES; size = size * 3 % 70001) {
		const auto count = std::min(size, BYTES - at);
		if (write(STDOUT_FILENO, bytes.data() + at, count) != static_cast<ssize_t>(count)) {
			return 2;
		}
		at += count;
	}
	if (then_fault) {
		*reinterpret_cast<volatile int *>(16) = 1;
	}
	return 0;
}

int check_input()
{
	std::vector<char> buffer(5000);
	std::uint32_t at = 0;
	for (;;) {
		const auto count = read(STDIN_FILENO, buffer.data(), buffer.size());
		if (count <= 0) {
			return at == BYTES ? 1 : 2;
		}
		for (ssize_t i = 0; i < count; ++i) {
			if (buffer[i] != byte_at(at++)) {
				return 3;
			}
		}
	}
}

int endless(const bool ignores)
{
	if (ignores) {
		signal(SIGPIPE, SIG_IGN);
	}
	const std::vector<char> bytes(3000, 'y');
	while (write(STDOUT_FILENO, bytes.data(), bytes.size()) > 0) {
	}
	return errno == EPIPE ? 5 : 6;
}

int part(const std::string_view what)
{
	if (what == "make" || what == "crash") {
		return make(what == "crash");
	}
	if (what == "check") {
		return check_input();
	}
	if (what == "endless" || what == "ignore") {
		return endless(what == "ignore");
	}
	if (what == "few") {
		char few[10];
		return read(STDIN_FILENO, few, sizeof(few)) == sizeof(few) ? 4 : 2;
	}
	if (what == "leave") {
		return fs::create(SECOND) ? 0 : 1;
	}
	return 0;
}

// The buffer by itself, through fs
void test_buffer()
{
	std::vector<char> bytes(fs::STREAM_SIZE, 'x');
	const auto put = [&bytes](const std::uint32_t count) {
		return fs::write(PATH, 0, std::span<const char>{bytes.data(), count});
	};
	const auto take = [&bytes](const std::uint32_t count) { return fs::read(PATH, 0, std::span<char>{bytes.data(), count}); };
	fs::Entry entry;
	check("made", fs::create(PATH) && fs::status(PATH, entry) && entry.type == fs::Type::STREAM && fs::size(PATH) == fs::NO_SIZE);
	check("not twice", !fs::create(PATH));
	check("empty: not yet", take(10) == fs::NOT_YET);
	std::uint32_t used = 0;
	for (auto count = put(bytes.size()); count != fs::NOT_YET && count != fs::NO_SIZE; count = put(bytes.size())) {
		used += count;
	}
	check("it holds its size", used == fs::STREAM_SIZE);
	check("full: not yet", put(1) == fs::NOT_YET);
	check("a small write whole or not at all", take(100) == 100 && put(101) == fs::NOT_YET && put(100) == 100);
	check("removed, unused: gone", fs::remove(PATH) && !fs::exists(PATH) && put(1) == fs::NO_SIZE);

	std::uint32_t made = 0;
	char name[] = "streams/0";
	while (made <= fs::MOST_STREAMS && fs::create(name)) {
		++made;
		++name[sizeof(name) - 2];
	}
	check("as many as there may be", made == fs::MOST_STREAMS);
	while (made > 0) {
		--name[sizeof(name) - 2];
		made -= fs::remove(name) ? 1 : 100;
	}
	check("and away again", made == 0);
}

} // namespace streamtest::detail

int main()
{
	namespace t = streamtest::detail;
	const auto arguments = qos::runtime::arguments();
	if (!arguments.empty()) {
		return t::part(arguments[0]);
	}
	t::test_buffer();
	t::check("a million bytes from one to the other", t::ends("make", "check", 0, 1));
	t::check("a writer that faults: all it wrote, then the end", t::ends("crash", "check", t::FAULT, 1));
	t::check("the reader ends: the writer too", t::ends("endless", "few", t::BROKEN_PIPE, 4));
	t::check("or write fails", t::ends("ignore", "few", 5, 4));
	t::check("a reader that reads nothing", t::ends("endless", "nothing", t::BROKEN_PIPE, 0));
	t::check("a writer that writes nothing", t::ends("nothing", "check", 0, 2));

	// no reader at all
	t::check("a stream without a reader", fs::create(t::PATH));
	const auto alone = t::start("endless", {.out = t::PATH});
	qos::runtime::rest(50000);
	t::check("its writer waits", qos::runtime::status(alone).status == qos::run::Status::RUNNING);
	t::check("until its name is gone", fs::remove(t::PATH) && t::exit_code_of(alone) == t::BROKEN_PIPE);

	t::check("no stream of that name: not started", t::start("nothing", {.in = "streams/none"}) == 0);
	t::check("one whose maker ended", t::exit_code_of(t::start("leave", {})) == 0);
	t::check("can't be used", t::start("nothing", {.in = t::SECOND}) == 0);
	t::check("and its place is free", fs::create(t::PATH) && fs::create(t::SECOND) && fs::remove(t::PATH) && fs::remove(t::SECOND));

	t::ends("make", "check", 0, 1);
	const auto before = memory::free_frames();	// with a pair like the ones to come not cleaned up yet
	std::uint32_t right = 0;
	for (int turn = 0; turn < 10; ++turn) {
		right += t::ends("make", "check", 0, 1) ? 1 : 0;
	}
	t::check("ten times", right == 10);
	t::check("the memory is back", memory::free_frames() + 50 > before);
	qos::runtime::println("streamtest: {} failed", t::failed);
	return static_cast<int>(t::failed);
}
