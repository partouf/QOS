// evtest: tests the event system from a program (the EVENT_* system calls,
// qos/runtime/events.h). Prints every check that fails and a summary; exits with the
// number of failures. Run twice in a row, the second run also shows that
// the first one's topics went when it ended (it creates them again).
#include "qos/modules/ata.h"
#include "qos/modules/events.h"
#include "qos/runtime/stream.h"
#include "qos/runtime/events.h"
#include "qos/runtime/system_call.h"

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
		qos::runtime::stream::err().write("evtest FAIL: "sv);
		qos::runtime::stream::err().write(what);
		qos::runtime::stream::err().write("\n"sv);
	}
}

void print_hex_byte(const std::uint32_t value)
{
	char text[2];
	constexpr char DIGITS[] = "0123456789ABCDEF";
	text[0] = DIGITS[(value >> 4) & 0xF];
	text[1] = DIGITS[value & 0xF];
	qos::runtime::stream::out().write(std::string_view{text, sizeof(text)});
}

// Take the next event out of the mailbox; whether it is this one (the
// sequence isn't compared)
bool receive_matches(const std::uint32_t topic, const std::uint32_t kind, const std::uint32_t key,
	const std::uint64_t data0 = 0)
{
	events::Event event{};
	return qos::runtime::receive(event) && event.topic == topic && event.kind == kind && event.key == key
		&& event.data[0] == data0;
}

// Take the next event out of the mailbox; its sequence, or ERROR if there was none
std::uint32_t receive_sequence()
{
	events::Event event{};
	return qos::runtime::receive(event) ? event.sequence : qos::syscall::ERROR;
}

// Try to take an event; whether there was none
bool receive_none()
{
	events::Event event{};
	return !qos::runtime::receive(event);
}

// Read-only data of the program: in a page without the writable bit
const char READ_ONLY[sizeof(events::Event)] = {1};

} // namespace evtest::detail

using namespace evtest::detail;

int main()
{
	constexpr std::uint32_t ERROR = qos::syscall::ERROR;

	// Topics
	const auto a = qos::runtime::create_topic("evtest.a"sv);
	check("create (or the last run's topic is still there)"sv, a != ERROR);
	check("create twice"sv, qos::runtime::create_topic("evtest.a"sv) == ERROR);
	check("find"sv, qos::runtime::find_topic("evtest.a"sv) == a);
	check("find unknown"sv, qos::runtime::find_topic("evtest.none"sv) == ERROR);
	check("empty name"sv, qos::runtime::create_topic(""sv) == ERROR);
	check("name too long"sv, qos::runtime::create_topic("evtest.0123456789abcdefgh"sv) == ERROR);
	check("modules-only topic not found"sv, qos::runtime::find_topic(ata::TOPIC) == ERROR);
	check("module's topic name taken"sv, qos::runtime::create_topic(ata::TOPIC) == ERROR);

	// Publish and receive: the whole message, 64-bit data included
	const auto sa = qos::runtime::subscribe(a, events::ANY);
	check("subscribe"sv, sa != ERROR);
	check("empty mailbox"sv, receive_none());
	const events::Event sent{a, 2, 1, 0x1234, {0x1122334455667788ull, 0xFFFFFFFF00000001ull}};
	check("publish"sv, qos::runtime::publish(sent));
	events::Event event{};
	check("receive"sv, qos::runtime::receive(event) && event.topic == a && event.kind == 2 && event.key == 1
		&& event.data[0] == sent.data[0] && event.data[1] == sent.data[1]);
	check("received once"sv, receive_none());
	check("reserved kind"sv, !qos::runtime::publish(events::Event{a, events::LOST, 1, 0, {0, 0}}));
	check("unknown topic"sv, !qos::runtime::publish(events::Event{0x1234, 1, 1, 0, {0, 0}}));

	// Sequence: the kernel numbers each topic's events, whatever was sent
	qos::runtime::publish(events::Event{a, 3, 1, 77, {0, 0}});
	qos::runtime::publish(events::Event{a, 3, 1, 77, {0, 0}});
	qos::runtime::publish(events::Event{a, 3, 1, 77, {0, 0}});
	const auto first_sequence = receive_sequence();
	check("sequence +1 per event, nothing merged"sv, first_sequence == event.sequence + 1
		&& receive_sequence() == first_sequence + 1 && receive_sequence() == first_sequence + 2 && receive_none());

	// Keys
	const auto b = qos::runtime::create_topic("evtest.b"sv);
	check("subscribe key 7"sv, b != ERROR && qos::runtime::subscribe(b, 7) != ERROR);
	qos::runtime::publish(events::Event{b, 1, 8, 0, {0, 0}});
	check("other key filtered"sv, receive_none());
	qos::runtime::publish(events::Event{b, 1, 7, 0, {0, 0}});
	check("key 7 arrives"sv, receive_matches(b, 1, 7) && receive_none());

	// Merging: only on a MERGE topic, never reordering
	check("topic flag other than MERGE refused"sv, qos::runtime::create_topic("evtest.x"sv, events::MODULES_ONLY) == ERROR);
	const auto m = qos::runtime::create_topic("evtest.m"sv, events::MERGE);
	check("MERGE topic"sv, m != ERROR && qos::runtime::subscribe(m, events::ANY) != ERROR);
	qos::runtime::publish(events::Event{m, 1, 5, 0, {9, 1}});
	qos::runtime::publish(events::Event{m, 1, 5, 0, {9, 1}});
	const auto merged = receive_sequence();
	check("equal events merged, the newer sequence"sv, merged != ERROR && receive_none());
	qos::runtime::publish(events::Event{m, 1, 5, 0, {9, 1}});
	qos::runtime::publish(events::Event{m, 2, 5, 0, {9, 1}});
	qos::runtime::publish(events::Event{m, 1, 5, 0, {9, 1}});
	check("A, B, A kept in order"sv, receive_matches(m, 1, 5, 9) && receive_matches(m, 2, 5, 9)
		&& receive_matches(m, 1, 5, 9) && receive_none());

	// Overflow: LOST with how many were dropped, then the first 32 in order
	for (std::uint32_t i = 0; i < 40; ++i) {
		qos::runtime::publish(events::Event{a, 6, 1, 0, {i, 0}});
	}
	bool order = receive_matches(ERROR, events::LOST, events::ANY, 8);
	for (std::uint32_t i = 0; i < 32; ++i) {
		order = order && receive_matches(a, 6, 1, i);
	}
	check("overflow: LOST (8 dropped), then the first 32"sv, order && receive_none());

	// Bad pointers: refused, and the event stays in the mailbox
	qos::runtime::publish(events::Event{a, 7, 1, 0, {0, 0}});
	check("receive into kernel memory"sv, qos::runtime::system_call(qos::syscall::EVENT_RECEIVE, 0x100000) == ERROR);
	check("receive into read-only memory"sv,
		qos::runtime::system_call(qos::syscall::EVENT_RECEIVE, reinterpret_cast<std::uintptr_t>(READ_ONLY)) == ERROR);
	check("event still there"sv, receive_matches(a, 7, 1) && receive_none());
	check("publish from kernel memory"sv, qos::runtime::system_call(qos::syscall::EVENT_PUBLISH, 0x100000) == ERROR);
	check("name in kernel memory"sv, qos::runtime::system_call(qos::syscall::EVENT_CREATE, 0x100000, 4) == ERROR);

	// Unsubscribing
	check("unsubscribe"sv, qos::runtime::unsubscribe(sa));
	check("unsubscribe twice"sv, !qos::runtime::unsubscribe(sa));
	check("unsubscribe unknown"sv, !qos::runtime::unsubscribe(0x1234));
	qos::runtime::publish(events::Event{a, 8, 1, 0, {0, 0}});
	check("nothing after unsubscribe"sv, receive_none());

	qos::runtime::stream::out().write("evtest: 0x"sv);
	print_hex_byte(checks);
	qos::runtime::stream::out().write(" checks, 0x"sv);
	print_hex_byte(failures);
	qos::runtime::stream::out().write(" failed\n"sv);
	return static_cast<int>(failures);
}
