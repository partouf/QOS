// Tracing a Linux program's system calls (tracing.h)
#include "tracing.h"
#include "threads.h"

#include "qos/runtime/print.h"
#include "qos/runtime/stream.h"

#include <algorithm>
#include <charconv>
#include <string>
#include <vector>

namespace linux_layer::tracing::detail {

enum class Which : std::uint8_t {
	NOTHING,
	ALL,
	FAILED,
	NUMBERS,
};
Which which = Which::NOTHING;
std::vector<std::uint32_t> numbers;	// Which::NUMBERS

bool is_traced(const std::uint32_t number, const std::intptr_t result)
{
	constexpr std::intptr_t LAST_ERROR = -4096;	// -4095..-1 are Linux's errors
	switch (which) {
	case Which::ALL:
		return true;
	case Which::FAILED:
		return result < 0 && result > LAST_ERROR;
	case Which::NUMBERS:
		return std::ranges::contains(numbers, number);
	case Which::NOTHING:
		break;
	}
	return false;
}

// Whether a call is read or write (its second argument the bytes, its
// result how many): those are shown too
bool has_data(const std::uint32_t number)
{
#if defined(__x86_64__)
	return number == 0 || number == 1;
#else
	return number == 3 || number == 4;
#endif
}

// The first bytes of data as text: what isn't printable as \xNN
std::string escaped(const char *data, const std::size_t size)
{
	constexpr std::size_t SHOWN = 48;
	constexpr char DIGITS[] = "0123456789abcdef";
	std::string text;
	for (std::size_t i = 0; i < std::min(size, SHOWN); ++i) {
		const auto byte = static_cast<unsigned char>(data[i]);
		if (byte == '\\' || byte == '"') {
			text += '\\';
			text += static_cast<char>(byte);
		} else if (byte >= 0x20 && byte < 0x7F) {
			text += static_cast<char>(byte);
		} else {
			text += "\\x";
			text += DIGITS[byte >> 4];
			text += DIGITS[byte & 0xF];
		}
	}
	if (size > SHOWN) {
		text += "...";
	}
	return text;
}

// Which argument of a call is a path (printed as text): 0 the first, 1 the
// second; -1 none. Linux's numbers: x86-64's, or i386's.
int path_argument(const std::uint32_t number)
{
#if defined(__x86_64__)
	switch (number) {
	case 2: case 4: case 6: case 21: case 59: case 80: case 82: case 83: case 84: case 85: case 87: case 89: case 90: case 92:
	case 137:	// open, stat, lstat, access, execve, chdir, rename, mkdir, rmdir, creat, unlink, readlink, chmod, truncate, statfs
		return 0;
	case 257: case 258: case 259: case 262: case 263: case 264: case 267: case 268: case 269: case 280: case 316: case 322:
	case 332: case 439:	// openat, mkdirat, mknodat, newfstatat, unlinkat, renameat, readlinkat, fchmodat, faccessat, utimensat,
		return 1;	// renameat2, execveat, statx, faccessat2
	default:
		return -1;
	}
#else
	switch (number) {
	case 5: case 8: case 10: case 11: case 12: case 15: case 33: case 38: case 39: case 40: case 85: case 99: case 106:
	case 107: case 195: case 196:	// open, creat, unlink, execve, chdir, chmod, access, rename, mkdir, rmdir, readlink,
		return 0;	// statfs, stat, lstat, stat64, lstat64
	case 295: case 296: case 300: case 301: case 302: case 305: case 306: case 307: case 383: case 439:
		return 1;	// openat, mkdirat, fstatat64, unlinkat, renameat, readlinkat, fchmodat, faccessat, statx, faccessat2
	default:
		return -1;
	}
#endif
}

} // namespace linux_layer::tracing::detail

namespace linux_layer::tracing {

bool start(const std::string_view which)
{
	if (which.empty() || which == "all" || which == "1") {
		detail::which = detail::Which::ALL;
		return true;
	}
	if (which == "failed") {
		detail::which = detail::Which::FAILED;
		return true;
	}
	std::vector<std::uint32_t> numbers;
	for (auto rest = which; !rest.empty();) {
		const auto comma = rest.find(',');
		const auto part = rest.substr(0, comma);
		std::uint32_t number = 0;
		const auto [end, error] = std::from_chars(part.data(), part.data() + part.size(), number);
		if (error != std::errc{} || end != part.data() + part.size()) {
			return false;
		}
		numbers.push_back(number);
		rest = comma == std::string_view::npos ? std::string_view{} : rest.substr(comma + 1);
	}
	if (numbers.empty()) {
		return false;
	}
	detail::numbers = std::move(numbers);
	detail::which = detail::Which::NUMBERS;
	return true;
}

bool is_on()
{
	return detail::which != detail::Which::NOTHING;
}

void waits_for_lock(const std::int32_t waiter, const std::int32_t holder, const std::uintptr_t call)
{
	qos::runtime::print(qos::runtime::stream::err(), "linux: [{}] waits for the lock: [{}] holds it, in call {}\n", waiter, holder,
		call);
}

void before(const system_calls::Registers &registers)
{
	const auto [number, a, b, c, d, e, f, flags] = registers;
	const bool is_shown = detail::which == detail::Which::ALL
		|| (detail::which == detail::Which::NUMBERS && std::ranges::contains(detail::numbers, static_cast<std::uint32_t>(number)));
	if (is_shown) {
		qos::runtime::print(qos::runtime::stream::err(), "linux: [{}] > {}({:#x}, {:#x}, {:#x}, {:#x}, {:#x}, {:#x})\n",
			threads::current().id, number, a, b, c, d, e, f);
	}
}

void after(const system_calls::Registers &registers, const std::intptr_t result)
{
	// (Linux's order: RDI, RSI, RDX, R10, R8, R9; in 32-bit EBX, ECX, EDX, ESI, EDI, EBP)
	const auto [number, a, b, c, d, e, f, flags] = registers;
	if (detail::which == detail::Which::NOTHING || !detail::is_traced(static_cast<std::uint32_t>(number), result)) {
		return;
	}
	// a path as text instead of its address (the call read it already: it is there)
	const auto path = detail::path_argument(static_cast<std::uint32_t>(number));
	const auto *pointer = path < 0 ? nullptr : reinterpret_cast<const char *>(path == 0 ? a : b);
	const std::string_view text = pointer != nullptr ? std::string_view{pointer} : std::string_view{"NULL"};	// utimensat(fd, NULL, ...)
	if (path == 0) {
		qos::runtime::print(qos::runtime::stream::err(), "linux: [{}] {}(\"{}\", {:#x}, {:#x}, {:#x}, {:#x}, {:#x}) = {}\n",
			threads::current().id, number, text, b, c, d, e, f, result);
		return;
	}
	if (path == 1) {
		qos::runtime::print(qos::runtime::stream::err(), "linux: [{}] {}({:#x}, \"{}\", {:#x}, {:#x}, {:#x}, {:#x}) = {}\n",
			threads::current().id, number, a, text, c, d, e, f, result);
		return;
	}
	if (detail::has_data(static_cast<std::uint32_t>(number)) && result > 0) {
		qos::runtime::print(qos::runtime::stream::err(), "linux: [{}] {}({:#x}, {:#x}, {:#x}, ...) = {} \"{}\"\n",
			threads::current().id, number, a, b, c, result,
			detail::escaped(reinterpret_cast<const char *>(b), static_cast<std::size_t>(result)));
		return;
	}
	qos::runtime::print(qos::runtime::stream::err(), "linux: [{}] {}({:#x}, {:#x}, {:#x}, {:#x}, {:#x}, {:#x}) = {}\n", threads::current().id, number, a, b, c, d,
		e, f, result);
}

} // namespace linux_layer::tracing
