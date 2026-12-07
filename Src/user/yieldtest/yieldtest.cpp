// yieldtest NAME COUNT: prints "NAME: turn i" COUNT times, giving the core
// away (the system call YIELD) after each; on a shared core
// (Docs/Cooperative.md) two of them take turns. Around every YIELD a value
// stays in the x87 register st(0), which a switch to another program must
// save and restore. Exits with 0 if every value came back, 1 if one
// didn't, 2 for bad arguments.
#include "qos/runtime/print.h"
#include "qos/runtime/program.h"
#include "qos/runtime/stream.h"
#include "qos/abi/syscall.h"

#include <charconv>
#include <cstdint>
#include <string_view>

namespace yieldtest::detail {

// value through st(0) across a YIELD: what comes back
double kept_across_yield(const double value)
{
	double back = 0;
	std::uint32_t number = qos::syscall::YIELD;
	asm volatile("fld qword ptr %2\n\t"
		"int 0x80\n\t"
		"fstp qword ptr %0"
		: "=m"(back), "+a"(number)
		: "m"(value)
		: "memory", "cc");
	return back;
}

} // namespace yieldtest::detail

int main()
{
	const auto arguments = qos::runtime::arguments();
	std::uint32_t count = 0;
	if (arguments.size() != 2 || std::from_chars(arguments[1].data(), arguments[1].data() + arguments[1].size(),
		count).ec != std::errc{}) {
		qos::runtime::println(qos::runtime::stream::err(), "usage: yieldtest NAME COUNT");
		return 2;
	}
	const auto name = arguments[0];
	std::uint32_t wrong = 0;
	for (std::uint32_t turn = 1; turn <= count; ++turn) {
		const double value = static_cast<double>(name.size() * 1000 + turn) + 0.25;
		const double back = yieldtest::detail::kept_across_yield(value);
		if (back != value) {
			++wrong;
		}
		qos::runtime::println("{}: turn {}{}", name, turn, back == value ? "" : " (st(0) changed)");
		qos::runtime::stream::out().flush();
	}
	qos::runtime::println("{}: done, {} wrong", name, wrong);
	return wrong == 0 ? 0 : 1;
}
