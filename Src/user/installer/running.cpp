#include "running.h"

#include "qos/runtime/print.h"
#include "qos/runtime/programs.h"

namespace installer::running::detail {

constexpr std::uint32_t REST = 10000;	// microseconds between looks at the program

} // namespace installer::running::detail

namespace installer::running {

bool ran(const std::string_view path, const std::initializer_list<std::string_view> arguments, const std::uint32_t clearance)
{
	const auto started = qos::runtime::run(path, arguments, qos::run::Sharing::ALLOWED, {}, clearance);
	if (!started) {
		qos::runtime::println("installer: /{}: {}", path, qos::runtime::describe(started.error()));
		return false;
	}
	auto now = qos::runtime::status(*started);
	while (now.status == qos::run::Status::RUNNING) {
		qos::runtime::rest(detail::REST);
		now = qos::runtime::status(*started);
	}
	return now.status == qos::run::Status::ENDED && now.exit_code == 0;
}

} // namespace installer::running
