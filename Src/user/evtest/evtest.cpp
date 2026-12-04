// evtest: tests the event system from a program (the EVENT_* system calls,
// qos/user/user.h). Prints every check that fails and a summary; exits with the
// number of failures. Run twice in a row, the second run also shows that
// the first one's topics went when it ended (it creates them again).
#include "qos/modules/ata.h"
#include "qos/modules/events.h"
#include "qos/user/stream.h"
#include "qos/user/user.h"

#include <cstdint>
#include <string_view>

using namespace std::literals;

namespace evtest::detail {

std::uint32_t checks;
std::uint32_t failures;

void check(const std::string_view what, const bool ok)
{
	++checks;
	if (!ok) {
		++failures;
		qos::user::stream::err().write("evtest FAIL: "sv);
		qos::user::stream::err().write(what);
		qos::user::stream::err().write("\n"sv);
	}
}

void print_hex_byte(const std::uint32_t value)
{
	char text[2];
	constexpr char DIGITS[] = "0123456789ABCDEF";
	text[0] = DIGITS[(value >> 4) & 0xF];
	text[1] = DIGITS[value & 0xF];
	qos::user::stream::out().write(std::string_view{text, sizeof(text)});
}

// Take the next event out of the mailbox; whether it is this one
bool receive_matches(const std::uint32_t topic, const std::uint32_t key, const std::uint32_t kind, const std::uint32_t first = 0)
{
	events::Event event{};
	return qos::user::receive(event) && event.topic == topic && event.key == key && event.kind == kind
		&& event.first == first;
}

// Try to take an event; whether there was none
bool receive_none()
{
	events::Event event{};
	return !qos::user::receive(event);
}

// Read-only data of the program: in a page without the writable bit
const char READ_ONLY[sizeof(events::Event)] = {1};

} // namespace evtest::detail

using namespace evtest::detail;

int main()
{
	constexpr std::uint32_t ERROR = qos::syscall::ERROR;

	// Topics
	const auto a = qos::user::create_topic("evtest.a"sv);
	check("create (or the last run's topic is still there)"sv, a != ERROR);
	check("create twice"sv, qos::user::create_topic("evtest.a"sv) == ERROR);
	check("find"sv, qos::user::find_topic("evtest.a"sv) == a);
	check("find unknown"sv, qos::user::find_topic("evtest.none"sv) == ERROR);
	check("empty name"sv, qos::user::create_topic(""sv) == ERROR);
	check("name too long"sv, qos::user::create_topic("evtest.0123456789abcdefgh"sv) == ERROR);
	check("modules-only topic not found"sv, qos::user::find_topic(ata::TOPIC) == ERROR);
	check("module's topic name taken"sv, qos::user::create_topic(ata::TOPIC) == ERROR);

	// Publish and receive
	const auto sa = qos::user::subscribe(a, events::ANY);
	check("subscribe"sv, sa != ERROR);
	check("empty mailbox"sv, receive_none());
	check("publish"sv, qos::user::publish(events::Event{a, 1, 2, 3, 4}));
	events::Event event{};
	check("receive"sv, qos::user::receive(event) && event == events::Event{a, 1, 2, 3, 4});
	check("received once"sv, receive_none());
	check("reserved kind"sv, !qos::user::publish(events::Event{a, 1, events::LOST, 0, 0}));
	check("unknown topic"sv, !qos::user::publish(events::Event{0x1234, 1, 1, 0, 0}));

	// Keys
	const auto b = qos::user::create_topic("evtest.b"sv);
	check("subscribe key 7"sv, b != ERROR && qos::user::subscribe(b, 7) != ERROR);
	qos::user::publish(events::Event{b, 8, 1, 0, 0});
	check("other key filtered"sv, receive_none());
	qos::user::publish(events::Event{b, 7, 1, 0, 0});
	check("key 7 arrives"sv, receive_matches(b, 7, 1) && receive_none());

	// Merging and overflow
	qos::user::publish(events::Event{a, 5, 1, 9, 1});
	qos::user::publish(events::Event{a, 5, 1, 9, 1});
	check("identical events merged"sv, receive_matches(a, 5, 1, 9) && receive_none());
	qos::user::publish(events::Event{a, 5, 1, 9, 1});
	qos::user::publish(events::Event{a, 5, 2, 9, 1});
	qos::user::publish(events::Event{a, 5, 1, 9, 1});
	check("A, B, A kept in order"sv, receive_matches(a, 5, 1, 9) && receive_matches(a, 5, 2, 9)
		&& receive_matches(a, 5, 1, 9) && receive_none());
	for (std::uint32_t i = 0; i < 40; ++i) {
		qos::user::publish(events::Event{a, 6, 1, i, 1});
	}
	bool order = receive_matches(ERROR, events::ANY, events::LOST);
	for (std::uint32_t i = 0; i < 32; ++i) {
		order = order && receive_matches(a, 6, 1, i);
	}
	check("overflow: LOST, then the first 32"sv, order && receive_none());

	// Bad pointers: refused, and the event stays in the mailbox
	qos::user::publish(events::Event{a, 7, 1, 0, 0});
	check("receive into kernel memory"sv, qos::user::system_call(qos::syscall::EVENT_RECEIVE, 0x100000) == ERROR);
	check("receive into read-only memory"sv,
		qos::user::system_call(qos::syscall::EVENT_RECEIVE, reinterpret_cast<std::uintptr_t>(READ_ONLY)) == ERROR);
	check("event still there"sv, receive_matches(a, 7, 1) && receive_none());
	check("publish from kernel memory"sv, qos::user::system_call(qos::syscall::EVENT_PUBLISH, 0x100000) == ERROR);
	check("name in kernel memory"sv, qos::user::system_call(qos::syscall::EVENT_CREATE, 0x100000, 4) == ERROR);

	// Unsubscribing
	check("unsubscribe"sv, qos::user::unsubscribe(sa));
	check("unsubscribe twice"sv, !qos::user::unsubscribe(sa));
	check("unsubscribe unknown"sv, !qos::user::unsubscribe(0x1234));
	qos::user::publish(events::Event{a, 8, 1, 0, 0});
	check("nothing after unsubscribe"sv, receive_none());

	qos::user::stream::out().write("evtest: 0x"sv);
	print_hex_byte(checks);
	qos::user::stream::out().write(" checks, 0x"sv);
	print_hex_byte(failures);
	qos::user::stream::out().write(" failed\n"sv);
	return static_cast<int>(failures);
}
