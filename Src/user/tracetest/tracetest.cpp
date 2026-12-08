// tracetest: stack traces with the port cpptrace. Takes a trace three
// functions deep and checks that its frames name those functions, this
// file and a line; then the same for the trace a cpptrace::runtime_error
// carries from where it was thrown. Prints both traces and a line per
// check; exits with the number of checks that failed.
#include "qos/runtime/print.h"
#include "qos/runtime/stream.h"

#include <cpptrace/cpptrace.hpp>

#include <algorithm>
#include <string>
#include <string_view>

namespace tracetest::detail {

using namespace std::literals;

int failures = 0;

void check(const std::string_view name, const bool passed)
{
	qos::runtime::println("{} {}", passed ? "pass"sv : "FAIL"sv, name);
	if (!passed) {
		++failures;
	}
}

// Whether the trace has a frame in function (a part of its name), in this
// file, with a line
bool has_frame(const cpptrace::stacktrace &trace, const std::string_view function)
{
	return std::ranges::any_of(trace.frames, [function](const cpptrace::stacktrace_frame &frame) {
		return frame.symbol.find(function) != std::string::npos
			&& frame.filename.find("tracetest.cpp") != std::string::npos && frame.line.has_value()
			&& frame.line.value() > 0;
	});
}

[[gnu::noinline]] cpptrace::stacktrace level_three()
{
	return cpptrace::generate_trace();
}

[[gnu::noinline]] cpptrace::stacktrace level_two()
{
	auto trace = level_three();
	asm volatile("");	// not a tail call: level_two stays on the stack
	return trace;
}

[[gnu::noinline]] cpptrace::stacktrace level_one()
{
	auto trace = level_two();
	asm volatile("");
	return trace;
}

[[gnu::noinline]] void throw_deep(const int depth)
{
	if (depth == 0) {
		throw cpptrace::runtime_error("thrown 3 calls down");
	}
	throw_deep(depth - 1);
	asm volatile("");
}

} // namespace tracetest::detail

int main()
{
	namespace detail = tracetest::detail;
	const auto trace = detail::level_one();
	qos::runtime::println("{}", trace.to_string());
	detail::check("a trace names level_three, level_two, level_one and main, with file and line",
		detail::has_frame(trace, "level_three") && detail::has_frame(trace, "level_two")
		&& detail::has_frame(trace, "level_one") && detail::has_frame(trace, "main"));

	try {
		detail::throw_deep(3);
		detail::check("a cpptrace::runtime_error carries its trace", false);
	} catch (const cpptrace::runtime_error &error) {
		qos::runtime::println("{}", error.trace().to_string());
		detail::check("a cpptrace::runtime_error carries its trace",
			std::string_view{error.message()} == "thrown 3 calls down" && detail::has_frame(error.trace(), "throw_deep"));
	}
	qos::runtime::println("tracetest: {} failed", detail::failures);
	return detail::failures;
}
