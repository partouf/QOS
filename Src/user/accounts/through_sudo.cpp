#include "through_sudo.h"

#include "qos/runtime/print.h"
#include "qos/runtime/program.h"
#include "qos/runtime/programs.h"

#include <cstdint>
#include <string>
#include <vector>

namespace accounts {

bool through_sudo(const std::string_view program, const std::span<const std::string_view> arguments)
{
	constexpr std::string_view SUDO = "sbin/sudo";
	constexpr std::uint32_t REST = 10000;	// microseconds between looks
	const auto self = "/" + std::string{qos::runtime::program_name()};
	std::vector<std::string_view> words{self};
	words.insert(words.end(), arguments.begin(), arguments.end());
	const auto started = qos::runtime::run(SUDO, words, qos::run::Sharing::ALLOWED);
	if (!started) {
		qos::runtime::println(qos::runtime::stream::err(), "{}: /{}: {}", program, SUDO, qos::runtime::describe(started.error()));
		return false;
	}
	auto now = qos::runtime::status(*started);
	while (now.status == qos::run::Status::RUNNING) {
		qos::runtime::rest(REST);
		now = qos::runtime::status(*started);
	}
	return now.status == qos::run::Status::ENDED && now.exit_code == 0;
}

} // namespace accounts
