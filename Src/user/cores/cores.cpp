// cores: which processors programs share (Docs/Cooperative.md)
//   cores                what each runs
//   cores --share N      processor N shared from now on
//   cores --unshare N    no new programs on it; no longer shared as soon as
//                        the last program or thread there has ended
// Changing it needs clearance 3 or lower (sudo cores ...). Exit code 1 if it
// can't be done, 2 for wrong arguments, 3 if refused.
#include "qos/modules/cpus.h"
#include "qos/modules/programs.h"
#include "qos/runtime/print.h"
#include "qos/runtime/program.h"
#include "qos/runtime/stream.h"

#include <charconv>
#include <cstdint>
#include <optional>
#include <string_view>

namespace cores::detail {

using namespace std::literals;

std::string_view use_of(const std::uint32_t cpu)
{
	return cpu == 0 ? "the kernel"sv
		: cpus::is_leaving(cpu) ? "shared, until its last program ends"sv
		: cpus::is_shared(cpu) ? "shared"sv : "one program at a time"sv;
}

std::optional<std::uint32_t> number_of(const std::string_view text)
{
	std::uint32_t number = 0;
	const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), number);
	return error == std::errc{} && end == text.data() + text.size() ? std::optional{number} : std::nullopt;
}

template <typename... Values>
int refuse(const int code, const fmt::format_string<Values...> format, Values &&...values)
{
	qos::runtime::println(qos::runtime::stream::err(), "cores: {}", fmt::format(format, std::forward<Values>(values)...));
	return code;
}

int share(const std::uint32_t cpu)
{
	if (cpus::is_shared(cpu) && !cpus::is_leaving(cpu)) {
		return refuse(1, "processor {} is shared already", cpu);
	}
	if (!cpus::share(cpu)) {
		return refuse(1, "processor {} runs a program that has it to itself (tasklist shows which)", cpu);
	}
	qos::runtime::println("processor {} is shared now", cpu);
	return 0;
}

int unshare(const std::uint32_t cpu)
{
	if (!cpus::is_shared(cpu)) {
		return refuse(1, "processor {} isn't shared", cpu);
	}
	if (!cpus::unshare(cpu)) {
		return refuse(1, "processor {} is the only one that is shared: sh couldn't start programs", cpu);
	}
	qos::runtime::println("processor {} gets no new programs; it stays shared until the last one there ends (tasklist shows them)", cpu);
	return 0;
}

} // namespace cores::detail

int main()
{
	using namespace std::literals;
	namespace detail = cores::detail;
	const auto arguments = qos::runtime::arguments();
	if (arguments.empty()) {
		for (std::uint32_t cpu = 0; cpu < cpus::count(); ++cpu) {
			qos::runtime::println("{:3}  {}", cpu, detail::use_of(cpu));
		}
		return 0;
	}
	const auto cpu = arguments.size() == 2 ? detail::number_of(arguments[1]) : std::nullopt;
	const bool is_share = arguments[0] == "--share"sv;
	if (!cpu || (!is_share && arguments[0] != "--unshare"sv)) {
		qos::runtime::println(qos::runtime::stream::err(), "usage: cores [--share N | --unshare N]");
		return 2;
	}
	if (*cpu == 0 || *cpu >= cpus::count()) {
		return detail::refuse(1, "{}", *cpu == 0 ? "processor 0 is the kernel's"sv : "no such processor"sv);
	}
	if (qos::runtime::clearance() > programs::CLEARANCE_PRIVILEGED_USERS) {
		return detail::refuse(3, "requires clearance {}: sudo cores {} {}", programs::CLEARANCE_PRIVILEGED_USERS, arguments[0], *cpu);
	}
	return is_share ? detail::share(*cpu) : detail::unshare(*cpu);
}
