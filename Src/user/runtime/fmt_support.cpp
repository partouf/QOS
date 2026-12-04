// {fmt}'s way of reporting an error or a failed assertion (qos/user/format.h:
// FMT_CUSTOM_ASSERT_FAIL, and FMT_THROW leads here too): print it and end
// the program, as throw.cpp does for libstdc++. The message is the text of
// the FMT_THROW expression ("format_error(message)"): the real message
// would need std::runtime_error. Format strings are checked at compile
// time, so this happens with fmt::runtime(...) only. Linked into every
// program; --gc-sections drops it from programs that don't use {fmt}.
#include "qos/user/format.h"
#include "qos/user/stream.h"
#include "qos/user/user.h"

#include <string_view>

void fmt::assert_fail(const char *file, const int line, const char *message)
{
	using namespace std::literals;
	qos::user::detail::flush_streams();	// what the program printed before comes first
	qos::user::stream::err().write("fmt: "sv);
	qos::user::stream::err().write(std::string_view{message});
	qos::user::stream::err().write("\n"sv);
	qos::user::exit(qos::syscall::ERROR);
}
