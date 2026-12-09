// stdin, stdout and stderr of picolibc (third_party/picolibc): device
// streams on the runtime's standard streams (qos::runtime::stream::in(),
// out(), err()). stdout hands each character to the runtime's stream,
// which buffers it by line, so printing through FILE and through
// qos::runtime::print goes into the same buffer and stays in order.
// stderr collects a line here first (the runtime's err() doesn't buffer,
// and a character at a time would be a module call each): out at a
// newline, at fflush(stderr), before reading stdin and at the exit.
// (picolibc's own, POSIX_CONSOLE, would buffer stdout once more in front
// of the runtime.)
#include "console.h"

#include <stdio.h>

#include "qos/runtime/stream.h"

#include <cstddef>
#include <span>

namespace qos::posix::console::detail {

constexpr std::size_t ERROR_LINE_MAX = 128;

char error_line[ERROR_LINE_MAX];
std::size_t error_used;

bool flush_error_line()
{
	const std::span<const char> line{error_line, error_used};
	error_used = 0;
	return line.empty() || qos::runtime::stream::err().write(line) == line.size();
}

int put_out(const char c, FILE *)
{
	return qos::runtime::stream::out().write(std::span<const char>{&c, 1}) == 1 ? static_cast<unsigned char>(c)
										   : _FDEV_ERR;
}

int put_err(const char c, FILE *)
{
	error_line[error_used++] = c;
	if ((c == '\n' || error_used == ERROR_LINE_MAX) && !flush_error_line()) {
		return _FDEV_ERR;
	}
	return static_cast<unsigned char>(c);
}

int get_in(FILE *)
{
	flush_error_line();
	char c;
	return qos::runtime::stream::in().read(std::span<char>{&c, 1}) == 1 ? static_cast<unsigned char>(c)
									    : _FDEV_EOF;
}

int flush_out(FILE *)
{
	return qos::runtime::stream::out().flush() ? 0 : _FDEV_ERR;
}

int flush_err(FILE *)
{
	return flush_error_line() && qos::runtime::stream::err().flush() ? 0 : _FDEV_ERR;
}

constinit FILE standard_in = FDEV_SETUP_STREAM(nullptr, get_in, nullptr, __SRD);
constinit FILE standard_out = FDEV_SETUP_STREAM(put_out, nullptr, flush_out, __SWR);
constinit FILE standard_err = FDEV_SETUP_STREAM(put_err, nullptr, flush_err, __SWR);

} // namespace qos::posix::console::detail

FILE *const stdin = &qos::posix::console::detail::standard_in;
FILE *const stdout = &qos::posix::console::detail::standard_out;
FILE *const stderr = &qos::posix::console::detail::standard_err;

void qos::posix::console::flush()
{
	detail::flush_error_line();
}
