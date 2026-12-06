// {fmt}'s way of reporting an error or a failed assertion (qos/runtime/format.h:
// FMT_CUSTOM_ASSERT_FAIL, and FMT_THROW leads here too): print it and end
// the program, as throw.cpp does for libstdc++. The message is the text of
// the FMT_THROW expression ("format_error(message)"): the real message
// would need std::runtime_error. Format strings are checked at compile
// time, so this happens with fmt::runtime(...) only. Linked into every
// program; --gc-sections drops it from programs that don't use {fmt}.
#include "qos/abi/syscall.h"
#include "qos/runtime/format.h"
#include "qos/runtime/stream.h"
#include "qos/runtime/program.h"

#include <string_view>

void fmt::assert_fail(const char *file, const int line, const char *message)
{
	using namespace std::literals;
	qos::runtime::detail::flush_streams();	// what the program printed before comes first
	qos::runtime::stream::err().write("fmt: "sv);
	qos::runtime::stream::err().write(std::string_view{message});
	qos::runtime::stream::err().write("\n"sv);
	qos::runtime::exit(qos::syscall::ERROR);
}
