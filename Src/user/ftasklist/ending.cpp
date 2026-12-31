#include "ending.h"

#include "qos/abi/run.h"
#include "qos/modules/channels.h"
#include "qos/runtime/print.h"
#include "qos/runtime/programs.h"
#include "qos/runtime/stream.h"

#include <fmt/format.h>

namespace ftasklist::ending::detail {

constexpr std::uint32_t LOOK_MICROSECONDS = 20000;	// at whether sudo ended

Outcome end_with_sudo(const std::uint32_t number, const std::string_view command, const std::uint32_t modes)
{
	const auto raw = channels::mode(channels::IN);
	static_cast<void>(channels::set_mode(channels::IN, modes));
	auto &out = qos::runtime::stream::out();
	qos::runtime::println("\fEnding {} ({}) needs sudo; Ctrl+C: not.", number, command);
	out.flush();
	const auto text = fmt::format("{}", number);
	const auto sudo = qos::runtime::run("sbin/sudo", {"kill", text}, qos::run::Sharing::ALLOWED);
	if (!sudo) {
		static_cast<void>(channels::set_mode(channels::IN, raw));
		return {fmt::format("{}: sudo didn't start: {}", number, qos::runtime::describe(sudo.error())), true};
	}
	auto status = qos::runtime::status(*sudo);
	while (status.status == qos::run::Status::RUNNING) {
		qos::runtime::rest(LOOK_MICROSECONDS);
		status = qos::runtime::status(*sudo);
	}
	static_cast<void>(channels::set_mode(channels::IN, raw));	// sudo's end put the defaults back
	if (status.status == qos::run::Status::ENDED && status.exit_code == 0) {
		return {fmt::format("{}: ending", number), true};
	}
	qos::runtime::print("\nNot ended. Any key: back to the list ");	// sudo's reason is above it
	out.flush();
	char key[64];	// a key's whole sequence
	static_cast<void>(channels::read(channels::IN, key));
	return {fmt::format("{}: not ended", number), true};
}

} // namespace ftasklist::ending::detail

namespace ftasklist::ending {

Outcome end(const std::uint32_t number, const std::string_view command, const std::uint32_t modes)
{
	qos::runtime::print("\x1b[?25h");	// the cursor: for sudo's question, and if this program ends too
	qos::runtime::stream::out().flush();
	switch (qos::runtime::end(number)) {
	case qos::run::EndResult::ENDING: return {fmt::format("{}: ending", number), true};
	case qos::run::EndResult::NO_PROGRAM: return {fmt::format("{}: has ended already", number), true};
	case qos::run::EndResult::NOT_ALLOWED: break;
	}
	return detail::end_with_sudo(number, command, modes);
}

} // namespace ftasklist::ending
