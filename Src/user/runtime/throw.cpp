// What libstdc++ calls instead of throwing (programs are built with
// -fno-exceptions): every std::__throw_* function its headers declare
// (bits/functexcept.h, hosted). Each prints what went wrong, for
// debugging, and ends the program with exit code syscall::ERROR, as an
// uncaught exception would. Including the declaring header makes the
// compiler check that the definitions match it.
#include "qos/abi/syscall.h"
#include "qos/runtime/stream.h"
#include "qos/runtime/program.h"

#include <bits/functexcept.h>
#include <string_view>

using namespace std::literals;

namespace qos::runtime::throw_functions::detail {

[[noreturn]] void fail(const std::string_view kind, const char *what = nullptr)
{
	qos::runtime::stream::err().write("uncaught std::"sv);
	qos::runtime::stream::err().write(kind);
	if (what != nullptr) {
		qos::runtime::stream::err().write(": "sv);
		qos::runtime::stream::err().write(what);
	}
	qos::runtime::stream::err().write("\n"sv);
	qos::runtime::exit(qos::syscall::ERROR);
}

} // namespace qos::runtime::throw_functions::detail

using namespace qos::runtime::throw_functions::detail;

namespace std {

void __throw_bad_exception() { fail("bad_exception"sv); }
void __throw_bad_alloc() { fail("bad_alloc"sv); }
void __throw_bad_array_new_length() { fail("bad_array_new_length"sv); }
void __throw_bad_cast() { fail("bad_cast"sv); }
void __throw_bad_typeid() { fail("bad_typeid"sv); }
void __throw_logic_error(const char *what) { fail("logic_error"sv, what); }
void __throw_domain_error(const char *what) { fail("domain_error"sv, what); }
void __throw_invalid_argument(const char *what) { fail("invalid_argument"sv, what); }
void __throw_length_error(const char *what) { fail("length_error"sv, what); }
void __throw_out_of_range(const char *what) { fail("out_of_range"sv, what); }
// what is a printf format; printed as it is
void __throw_out_of_range_fmt(const char *what, ...) { fail("out_of_range"sv, what); }
void __throw_runtime_error(const char *what) { fail("runtime_error"sv, what); }
void __throw_range_error(const char *what) { fail("range_error"sv, what); }
void __throw_overflow_error(const char *what) { fail("overflow_error"sv, what); }
void __throw_underflow_error(const char *what) { fail("underflow_error"sv, what); }
void __throw_ios_failure(const char *what) { fail("ios_base::failure"sv, what); }
void __throw_ios_failure(const char *what, int) { fail("ios_base::failure"sv, what); }
void __throw_system_error(int) { fail("system_error"sv); }
void __throw_future_error(int) { fail("future_error"sv); }
void __throw_bad_function_call() { fail("bad_function_call"sv); }

} // namespace std
