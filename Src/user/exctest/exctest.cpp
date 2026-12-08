// exctest [uncaught]: C++ exceptions in a program (built with
// -fexceptions, Docs/UserPrograms.md "Exceptions"). Without arguments: throws and catches in
// several ways, prints a line per check and exits with the number that
// failed. "uncaught": throws std::out_of_range and catches nothing, so
// std::terminate prints its message and the program ends with 134.
#include "qos/runtime/print.h"
#include "qos/runtime/program.h"
#include "qos/runtime/stream.h"

#include <exception>
#include <memory>
#include <new>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace exctest::detail {

using namespace std::literals;

struct Error {
	int code;
};

struct DerivedError : std::runtime_error {
	DerivedError() : std::runtime_error{"derived"} {}
};

int destroyed = 0;

struct Counted {
	~Counted() { ++destroyed; }
};

// Throws from a few frames down, each with an object to destroy
[[gnu::noinline]] void throw_from(const int depth)
{
	const Counted counted;
	if (depth == 0) {
		throw Error{42};
	}
	throw_from(depth - 1);
}

// More than a program can have. An explicit call: the compiler may leave
// out a new expression whose memory is never used
[[gnu::noinline]] void too_much()
{
	void *const block = ::operator new(0x7FF00000);
	::operator delete(block);
}

int failures = 0;

void check(const std::string_view name, const bool passed)
{
	qos::runtime::println("{} {}", passed ? "pass"sv : "FAIL"sv, name);
	if (!passed) {
		++failures;
	}
}

void run_checks()
{
	try {
		throw_from(3);
		check("a throw from 4 frames down", false);
	} catch (const Error &error) {
		check("a throw from 4 frames down", error.code == 42 && destroyed == 4);
	}

	try {
		throw 7;
	} catch (const long) {
		check("an int is not caught as a long", false);
	} catch (const int value) {
		check("an int is not caught as a long", value == 7);
	}

	try {
		throw DerivedError{};
	} catch (const std::exception &exception) {
		check("a derived class caught as std::exception", exception.what() == "derived"sv);
	}

	try {
		too_much();
		check("std::bad_alloc from new", false);
	} catch (const std::bad_alloc &) {
		check("std::bad_alloc from new", true);
	}

	try {
		const std::vector<int> numbers{1, 2, 3};
		static_cast<void>(numbers.at(3));
		check("std::out_of_range from at()", false);
	} catch (const std::out_of_range &) {
		check("std::out_of_range from at()", true);
	}

	try {
		static_cast<void>(std::stoi("seven"));
		check("std::invalid_argument from stoi()", false);
	} catch (const std::invalid_argument &) {
		check("std::invalid_argument from stoi()", true);
	}

	try {
		try {
			throw Error{1};
		} catch (...) {
			throw;
		}
	} catch (const Error &error) {
		check("a rethrow", error.code == 1);
	}

	const auto pointer = std::make_exception_ptr(Error{5});
	try {
		std::rethrow_exception(pointer);
	} catch (const Error &error) {
		check("std::exception_ptr", error.code == 5);
	}

	const auto owned = std::make_unique<Counted>();
	check("no exception active after all that", std::uncaught_exceptions() == 0 && owned != nullptr);
}

} // namespace exctest::detail

int main()
{
	namespace detail = exctest::detail;
	const auto arguments = qos::runtime::arguments();
	if (arguments.size() == 1 && arguments[0] == "uncaught") {
		throw std::out_of_range{"nobody catches this"};
	}
	if (!arguments.empty()) {
		qos::runtime::println(qos::runtime::stream::err(), "usage: exctest [uncaught]");
		return 255;
	}
	detail::run_checks();
	qos::runtime::println("exctest: {} failed", detail::failures);
	return detail::failures;
}
