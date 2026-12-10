// bin/typing: a typing exercise on the keyboard's events (qos/modules/keyboard.h).
// Shows a sentence, you type it (Backspace corrects, Enter or the last
// character ends it), and it says how many characters were wrong and how
// fast you typed, from the timer ticks in the events. Three sentences,
// then a summary; Esc stops. Started at boot (mods/startup): without a key
// in the first 30 seconds it ends, so a boot nobody watches goes on.
// Exits with 0, or 1 if there is no keyboard topic or no terminal (its
// output to a file, as under sbin/sshd).
#include "qos/modules/channels.h"
#include "qos/modules/keyboard.h"
#include "qos/runtime/print.h"
#include "qos/runtime/stream.h"
#include "qos/runtime/events.h"

#include <cstdint>
#include <string_view>

using namespace std::literals;

// Internal to this file
namespace typing::detail {

constexpr std::string_view SENTENCES[] = {
	"the quick brown fox jumps over the lazy dog"sv,
	"qos boots from a floppy into protected mode"sv,
	"events carry keys from the interrupt to you"sv,
};
constexpr std::uint32_t START_TIMEOUT = 30 * 100;	// timer ticks: 30 seconds
constexpr std::uint32_t TICKS_PER_SECOND = 100;
constexpr std::uint32_t MAX_TYPED = 80;

enum class Outcome : std::uint8_t {
	DONE,
	STOPPED,	// Esc
};

struct Result {
	std::uint32_t errors;
	std::uint32_t correct;
	std::uint32_t ticks;	// from the first character to the last
};

void echo(const char c)
{
	auto &out = qos::runtime::stream::out();
	out.write(std::string_view{&c, 1});
	out.flush();
}

// The next CHAR event's character and tick (waits for one); ignores the
// other kinds
char next_character(std::uint32_t &tick)
{
	events::Event event{};
	for (;;) {
		while (!qos::runtime::Mailbox::receive(event)) {
			qos::runtime::Mailbox::wait();
		}
		if (event.kind == keyboard::CHAR) {
			tick = keyboard::tick(event.data[1]);
			return keyboard::character(event.data[0]);
		}
	}
}

// Type one sentence; the result, or STOPPED on Esc
Outcome type_sentence(const std::string_view sentence, Result &result)
{
	char typed[MAX_TYPED];
	std::uint32_t length = 0;
	std::uint32_t first_tick = 0;
	std::uint32_t last_tick = 0;
	for (;;) {
		std::uint32_t tick = 0;
		const char c = next_character(tick);
		if (c == keyboard::ESCAPE) {
			return Outcome::STOPPED;
		}
		if (c == '\n') {
			break;
		}
		if (c == '\b') {
			if (length != 0) {
				--length;
				echo('\b');
			}
			continue;
		}
		if (c < ' ' || length == sizeof(typed)) {
			continue;
		}
		if (length == 0) {
			first_tick = tick;
		}
		typed[length++] = c;
		last_tick = tick;
		echo(c);
		if (length == sentence.size()) {
			break;
		}
	}
	echo('\n');
	result = Result{0, 0, last_tick - first_tick};
	const std::uint32_t longer = length > sentence.size() ? length : static_cast<std::uint32_t>(sentence.size());
	for (std::uint32_t i = 0; i < longer; ++i) {
		if (i < length && i < sentence.size() && typed[i] == sentence[i]) {
			++result.correct;
		} else {
			++result.errors;	// wrong, missing or extra
		}
	}
	return Outcome::DONE;
}

std::uint32_t characters_per_minute(const std::uint32_t characters, const std::uint32_t ticks)
{
	return ticks == 0 ? 0 : characters * 60 * TICKS_PER_SECOND / ticks;
}

} // namespace typing::detail

using namespace typing::detail;

int main()
{
	// what is typed on the terminal its output goes to: without one (its
	// output to a file, as under sbin/sshd) nobody could type
	const auto terminal = channels::terminal_of(channels::OUT);
	if (terminal == channels::NOT_A_TERMINAL) {
		qos::runtime::println(qos::runtime::stream::err(), "typing: needs a terminal (its output goes to a file)");
		return 1;
	}
	auto keys = qos::runtime::Topic::find(keyboard::TOPIC);
	if (!keys || !keys.subscribe(static_cast<std::uint32_t>(terminal))) {
		qos::runtime::println(qos::runtime::stream::err(), "typing: no keyboard");
		return 1;
	}
	qos::runtime::println("typing: type each sentence; Backspace corrects, Enter ends it, Esc stops.");
	qos::runtime::print("Press a key to start (30 s)... ");
	qos::runtime::stream::out().flush();
	if (!qos::runtime::Mailbox::wait(START_TIMEOUT)) {
		qos::runtime::println("no key, skipped");
		return 0;
	}
	events::Event event{};
	while (qos::runtime::Mailbox::receive(event)) {
		// the key that started it
	}
	echo('\n');

	Result total{0, 0, 0};
	std::uint32_t sentence_count = 0;
	for (const auto sentence : SENTENCES) {
		qos::runtime::println("Sentence {} of {}:\n  {}", sentence_count + 1, std::size(SENTENCES), sentence);
		qos::runtime::print("> ");
		qos::runtime::stream::out().flush();
		Result result{};
		if (type_sentence(sentence, result) == Outcome::STOPPED) {
			qos::runtime::println("\nstopped");
			break;
		}
		qos::runtime::println("  {} wrong, {} characters per minute", result.errors,
			characters_per_minute(result.correct, result.ticks));
		total.errors += result.errors;
		total.correct += result.correct;
		total.ticks += result.ticks;
		++sentence_count;
	}
	if (sentence_count != 0) {
		qos::runtime::println("typing: {} of {} sentences, {} wrong, {} characters per minute on average", sentence_count,
			std::size(SENTENCES), total.errors, characters_per_minute(total.correct, total.ticks));
	}
	return 0;
}
