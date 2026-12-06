// The start of every user program (linked in from Src/user/runtime, see
// compile.sh): what crt1.o, crti.o and crtbegin.o do for a hosted C++
// program, cut down to what QOS programs need.
//
// QKernel enters _start in ring 3 after binding its imports, with the
// stack as if _start(block) had been called: the program's name and
// arguments (qos/abi/arguments.h) above it. _start keeps the block for
// qos::runtime::arguments() / program_name() (qos/runtime/program.h, here
// too, with exit(); so constructors can use them as well), runs the global constructors
// (.preinit_array, then .init_array, front to back, as user.ld collects
// them), calls int main() and exits with its result. Constructors may
// call module exports: imports are bound before the program starts.
//
// Destructors aren't run (yet): the compiler registers the destructor of
// every global or function-local static object with __cxa_atexit, which
// here only accepts it. Nothing runs them on exit.
#include "qos/runtime/program.h"
#include "qos/runtime/system_call.h"

#include <cstdint>
#include <string_view>

int main();

namespace qos::runtime::crt0::detail {

using Constructor = void (*)();

void run_constructors(const Constructor *start, const Constructor *end)
{
	for (const Constructor *constructor = start; constructor != end; ++constructor) {
		(*constructor)();
	}
}

const qos::arguments::Block *argument_block = nullptr;	// set first thing

} // namespace qos::runtime::crt0::detail

// From user.ld
extern "C" const qos::runtime::crt0::detail::Constructor __preinit_array_start[], __preinit_array_end[];
extern "C" const qos::runtime::crt0::detail::Constructor __init_array_start[], __init_array_end[];

// Identifies "this program" for __cxa_atexit (one per program or library)
extern "C" {
QOS_EXPORT void *__dso_handle = &__dso_handle;
}

// Register a destructor to run at exit: accepted, never run (see above)
extern "C" QOS_EXPORT int __cxa_atexit(void (*destructor)(void *), void *object, void *dso)
{
	return 0;
}

extern "C" [[noreturn]] void _start(const qos::arguments::Block *block)
{
	qos::runtime::crt0::detail::argument_block = block;
	qos::runtime::crt0::detail::run_constructors(__preinit_array_start, __preinit_array_end);
	qos::runtime::crt0::detail::run_constructors(__init_array_start, __init_array_end);
	qos::runtime::exit(static_cast<std::uint32_t>(main()));
}

namespace qos::runtime {

void exit(const std::uint32_t code)
{
	detail::flush_streams();
	system_call(syscall::EXIT, code);
	__builtin_unreachable();
}

std::string_view Arguments::iterator::operator*() const
{
	return {reinterpret_cast<const char *>(at_->data), at_->size};
}

std::string_view Arguments::iterator::operator[](const difference_type n) const
{
	return *(*this + n);
}

std::string_view Arguments::operator[](const std::uint32_t index) const
{
	return index < count_ ? begin()[index] : std::string_view{};
}

Arguments arguments()
{
	const auto *block = crt0::detail::argument_block;
	return block != nullptr ? Arguments{reinterpret_cast<const arguments::Argument *>(block->list), block->count}
				: Arguments{};
}

std::string_view program_name()
{
	const auto *block = crt0::detail::argument_block;
	return block != nullptr ? std::string_view{reinterpret_cast<const char *>(block->name.data), block->name.size}
				: std::string_view{};
}

} // namespace qos::runtime
