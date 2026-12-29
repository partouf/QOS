// evtest: tests the event system from a program (the EVENT_* system calls,
// qos/runtime/events.h). Prints every check that fails and a summary; exits with the
// number of failures. Run twice in a row, the second run also shows that
// the first one's topics went when it ended (it creates them again).
#include "qos/modules/ata.h"
#include "qos/modules/channels.h"
#include "qos/modules/events.h"
#include "qos/modules/keyboard.h"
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
bool receive_matches(const qos::runtime::Topic &topic, const std::uint32_t kind, const std::uint32_t key,
	const std::uint64_t data0 = 0)
{
	events::Event event{};
	return qos::runtime::Mailbox::receive(event) && event.topic == topic.id() && event.kind == kind && event.key == key
		&& event.data[0] == data0;
}

// Take the next event out of the mailbox; its sequence, or ERROR if there was none
std::uint32_t receive_sequence()
{
	events::Event event{};
	return qos::runtime::Mailbox::receive(event) ? event.sequence : qos::syscall::ERROR;
}

// Try to take an event; whether there was none
bool receive_none()
{
	events::Event event{};
	return !qos::runtime::Mailbox::receive(event);
}

// Read-only data of the program: in a page without the writable bit
const char READ_ONLY[sizeof(events::Event)] = {1};

} // namespace evtest::detail

using namespace evtest::detail;

int main()
{
	constexpr std::uint32_t ERROR = qos::syscall::ERROR;

	// Topics
	auto a = qos::runtime::Topic::create("evtest.a"sv);
	check("create (or the last run's topic is still there)"sv, static_cast<bool>(a));
	check("create twice"sv, !qos::runtime::Topic::create("evtest.a"sv));
	check("find"sv, qos::runtime::Topic::find("evtest.a"sv) == a);
	check("find unknown"sv, !qos::runtime::Topic::find("evtest.none"sv));
	check("empty name"sv, !qos::runtime::Topic::create(""sv));
	check("name too long"sv, !qos::runtime::Topic::create("evtest.0123456789abcdefgh"sv));
	check("modules-only topic not found"sv, !qos::runtime::Topic::find(ata::TOPIC));
	check("module's topic name taken"sv, !qos::runtime::Topic::create(ata::TOPIC));

	// The keyboard: only what is typed on a terminal of this program's own
	for (std::uint32_t terminal = 0; terminal < channels::TERMINALS; ++terminal) {
		const auto is_own = [terminal](const channels::Channel channel) {
			return static_cast<std::uint32_t>(channels::terminal_of(channel)) == terminal;
		};
		auto keys = qos::runtime::Topic::find(keyboard::TOPIC);
		check("keys of own terminals, of no other"sv,
			keys && keys.subscribe(terminal) == (is_own(channels::IN) || is_own(channels::OUT) || is_own(channels::ERR)));
	}
	auto all_keys = qos::runtime::Topic::find(keyboard::TOPIC);
	check("keys of every terminal refused"sv, all_keys && !all_keys.subscribe());

	// Publish and receive: the whole message, 64-bit data included
	check("subscribe"sv, a.subscribe());
	check("empty mailbox"sv, receive_none());
	check("publish"sv, a.publish(2, 1, 0x1122334455667788ull, 0xFFFFFFFF00000001ull));
	events::Event event{};
	check("receive"sv, qos::runtime::Mailbox::receive(event) && event.topic == a.id() && event.kind == 2 && event.key == 1
		&& event.data[0] == 0x1122334455667788ull && event.data[1] == 0xFFFFFFFF00000001ull);
	check("received once"sv, receive_none());
	check("reserved kind"sv, !a.publish(events::LOST, 1));
	check("unknown topic"sv, !qos::runtime::Topic{0x1234}.publish(1, 1));

	// Sequence: the kernel numbers each topic's events, whatever was sent
	a.publish(3, 1);
	a.publish(3, 1);
	a.publish(3, 1);
	const auto first_sequence = receive_sequence();
	check("sequence +1 per event, nothing merged"sv, first_sequence == event.sequence + 1
		&& receive_sequence() == first_sequence + 1 && receive_sequence() == first_sequence + 2 && receive_none());

	// Keys
	auto b = qos::runtime::Topic::create("evtest.b"sv);
	check("subscribe key 7"sv, b && b.subscribe(7));
	b.publish(1, 8);
	check("other key filtered"sv, receive_none());
	b.publish(1, 7);
	check("key 7 arrives"sv, receive_matches(b, 1, 7) && receive_none());

	// Merging: only on a MERGE topic, never reordering
	check("topic flag other than MERGE refused"sv, !qos::runtime::Topic::create("evtest.x"sv, events::MODULES_ONLY));
	auto m = qos::runtime::Topic::create("evtest.m"sv, events::MERGE);
	check("MERGE topic"sv, m && m.subscribe());
	m.publish(1, 5, 9, 1);
	m.publish(1, 5, 9, 1);
	const auto merged = receive_sequence();
	check("equal events merged, the newer sequence"sv, merged != ERROR && receive_none());
	m.publish(1, 5, 9, 1);
	m.publish(2, 5, 9, 1);
	m.publish(1, 5, 9, 1);
	check("A, B, A kept in order"sv, receive_matches(m, 1, 5, 9) && receive_matches(m, 2, 5, 9)
		&& receive_matches(m, 1, 5, 9) && receive_none());

	// Overflow: LOST with how many were dropped, then the first 32 in order
	for (std::uint32_t i = 0; i < 40; ++i) {
		a.publish(6, 1, i);
	}
	bool order = receive_matches(qos::runtime::Topic{}, events::LOST, events::ANY, 8);
	for (std::uint32_t i = 0; i < 32; ++i) {
		order = order && receive_matches(a, 6, 1, i);
	}
	check("overflow: LOST (8 dropped), then the first 32"sv, order && receive_none());

	// Bad pointers: refused, and the event stays in the mailbox
	a.publish(7, 1);
	check("receive into kernel memory"sv, qos::runtime::system_call(qos::syscall::EVENT_RECEIVE, 0x100000) == ERROR);
	check("receive into read-only memory"sv,
		qos::runtime::system_call(qos::syscall::EVENT_RECEIVE, reinterpret_cast<std::uintptr_t>(READ_ONLY)) == ERROR);
	check("event still there"sv, receive_matches(a, 7, 1) && receive_none());
	check("publish from kernel memory"sv, qos::runtime::system_call(qos::syscall::EVENT_PUBLISH, 0x100000) == ERROR);
	check("name in kernel memory"sv, qos::runtime::system_call(qos::syscall::EVENT_CREATE, 0x100000, 4) == ERROR);

	// Unsubscribing
	const auto subscription = a.subscription();
	check("unsubscribe"sv, a.unsubscribe() && !a.is_subscribed());
	check("unsubscribe twice"sv, !a.unsubscribe()
		&& qos::runtime::system_call(qos::syscall::EVENT_UNSUBSCRIBE, subscription) == ERROR);
	check("unsubscribe unknown"sv, qos::runtime::system_call(qos::syscall::EVENT_UNSUBSCRIBE, 0x1234) == ERROR);
	a.publish(8, 1);
	check("nothing after unsubscribe"sv, receive_none());

	qos::runtime::stream::out().write("evtest: 0x"sv);
	print_hex_byte(checks);
	qos::runtime::stream::out().write(" checks, 0x"sv);
	print_hex_byte(failures);
	qos::runtime::stream::out().write(" failed\n"sv);
	return static_cast<int>(failures);
}
