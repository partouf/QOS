// pages: the address space of a program (this one without an argument) on
// QKernel's output, terminal 0 and the serial port (the system call
// DEBUG_PAGES, qos/abi/syscall.h): runs of pages with their rights, frames
// and the part of the layout they are in. For debugging. Exits with 0, or
// 1 if the number isn't a running program's or isn't a number.
#include "qos/runtime/debug.h"
#include "qos/runtime/print.h"
#include "qos/runtime/program.h"

#include <charconv>
#include <cstdint>
#include <string_view>

int main()
{
	const auto arguments = qos::runtime::arguments();
	std::uint32_t number = 0;
	if (!arguments.empty()) {
		const std::string_view text = arguments.front();
		const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), number);
		if (error != std::errc{} || end != text.data() + text.size()) {
			qos::runtime::print(qos::runtime::stream::err(), "pages: not a program's number: {}\n", text);
			return 1;
		}
	}
	if (!qos::runtime::debug_pages(number)) {
		qos::runtime::print(qos::runtime::stream::err(), "pages: no program {} runs\n", number);
		return 1;
	}
	return 0;
}
