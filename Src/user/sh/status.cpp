#include "status.h"

#include "qos/runtime/programs.h"

namespace sh::status::detail {

constexpr std::uint32_t NO_PROGRAM = 0;	// program numbers start at 1

std::uint32_t program = NO_PROGRAM;	// the last command's, NO_PROGRAM if it was none
std::uint32_t code = SUCCESS;		// set(), or the exit code ended() saw

} // namespace sh::status::detail

namespace sh::status {

void set(const std::uint32_t code)
{
	detail::program = detail::NO_PROGRAM;
	detail::code = code;
}

void started(const std::uint32_t program)
{
	detail::program = program;
	detail::code = FAILURE;
}

void ended(const std::uint32_t exit_code)
{
	detail::code = exit_code;
}

std::uint32_t last()
{
	if (detail::program == detail::NO_PROGRAM) {
		return detail::code;
	}
	const auto now = qos::runtime::status(detail::program);
	if (now.status == qos::run::Status::ENDED) {
		detail::code = now.exit_code;
	}
	return detail::code;	// RUNNING: FAILURE; NO_PROGRAM: the exit code seen at its end
}

} // namespace sh::status
