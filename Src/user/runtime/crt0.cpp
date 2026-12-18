// The start of every user program (linked in from Src/user/runtime, see
// compile.sh): what crt1.o, crti.o and crtbegin.o do for a hosted C++
// program, cut down to what QOS programs need.
//
// QKernel enters _start in ring 3 after binding its imports, with the
// stack as if _start(block) had been called: the program's name and
// arguments (qos/abi/arguments.h) above it. _start keeps the block for
// qos::runtime::arguments() / program_name() / parent() (qos/runtime/program.h, here
// too, with exit(); so constructors can use them as well), joins the
// environment group of the program that started it, or a new one
// (userenv::join, qos::runtime::userenv_group()) and fills environ from it
// (libposix), runs the global
// constructors (.preinit_array, then the shared libraries' init arrays in
// the order the block lists them, each library after those it needs, then
// the program's .init_array; front to back, as user.ld collects them;
// QKernel loads and relocates the libraries but runs none of their code), calls main(argc, argv, envp) (a C++ program's int main() and
// main(argc, argv) as well: on i386 the caller removes the arguments, so
// they don't disturb a main with fewer; argv points at the kernel's texts,
// which end with '\0'; envp is the C library's environ, as on Unix, which
// Zig's start code reads) and exits with its result through the C
// library's exit (picolibc): the atexit handlers and the destructors of
// global and function-local static objects (registered with __cxa_atexit),
// .fini_array (the libraries' fini arrays last, last library first: a
// destructor of priority 101, sorted to the front of .fini_array, which
// runs back to front), then _exit (Src/user/compat/posix), which flushes the
// streams.
// Constructors may call module exports: imports are bound before the
// program starts.
#include "qos/abi/syscall.h"
#include "qos/runtime/program.h"
#include "qos/runtime/system_call.h"
#include "qos/runtime/thread_storage.h"

#include <cstdint>
#include <cstdlib>
#include <string_view>

// main, whichever way the program defines it (int main(), int main(int,
// char **) or int main(int, char **, char **)): called as C calls it, with
// argc, argv and envp on the stack, which a main that takes fewer ignores. C++ code may not call main, hence the other
// name; and this file is compiled without LTO (tools/build_lib.sh,
// static_library), as a C start file is, so the two forms are never
// compared.
extern "C" int main_with_arguments(int argc, char **argv, char **envp) __asm__("main");
extern "C" char **environ;	// picolibc's

// libposix's (Src/user/compat/posix/environment.h): environ from the
// environment group. libposix is in every program's link (libc.so).
namespace qos::posix::environment {
void load();
}

namespace qos::runtime::crt0::detail {

using Constructor = void (*)();

void run_constructors(const Constructor *start, const Constructor *end)
{
	for (const Constructor *constructor = start; constructor != end; ++constructor) {
		(*constructor)();
	}
}

const qos::arguments::Block *argument_block = nullptr;	// set first thing
userenv::Group userenv_group = userenv::Group::NONE;	// joined next

const qos::arguments::Library *libraries_of(const qos::arguments::Block &block)
{
	return reinterpret_cast<const qos::arguments::Library *>(block.libraries);
}

void run_library_constructors(const qos::arguments::Block &block)
{
	const auto *libraries = libraries_of(block);
	for (std::uint32_t i = 0; i < block.library_count; ++i) {
		const auto *start = reinterpret_cast<const Constructor *>(libraries[i].init_array);
		run_constructors(start, start + libraries[i].init_count);
	}
}

// At the exit, after the program's own destructors: the libraries' fini
// arrays, the last library first, each back to front
[[gnu::destructor(101)]] void run_library_destructors()
{
	if (argument_block == nullptr) {
		return;
	}
	const auto &block = *argument_block;
	const auto *libraries = libraries_of(block);
	for (std::uint32_t i = block.library_count; i > 0; --i) {
		const auto *start = reinterpret_cast<const Constructor *>(libraries[i - 1].fini_array);
		for (std::uint32_t j = libraries[i - 1].fini_count; j > 0; --j) {
			start[j - 1]();
		}
	}
}

} // namespace qos::runtime::crt0::detail

namespace qos::runtime::crt0 {

// In a copy of the program (copy_program.cpp): started by original, and in
// its environment group
void become_copy_of(const std::uint32_t original)
{
	// the block lies on the program's own stack, above all that main() uses
	const_cast<qos::arguments::Block *>(detail::argument_block)->parent = original;
	detail::userenv_group = userenv::join(original);
}

} // namespace qos::runtime::crt0

// From user.ld
extern "C" const qos::runtime::crt0::detail::Constructor __preinit_array_start[], __preinit_array_end[];
extern "C" const qos::runtime::crt0::detail::Constructor __init_array_start[], __init_array_end[];

namespace qos::runtime::stack_protector {
void start(const qos::arguments::Block &block);	// stack_protector.cpp
}

// Unprotected itself: the canary changes while it runs. The main thread's
// block of thread-local storage first (errno, the C library's locks), on
// this frame, which lasts as long as the program
extern "C" [[noreturn, gnu::no_stack_protector]] void _start(const qos::arguments::Block *block)
{
	auto *const thread_block = static_cast<char *>(__builtin_alloca(qos::runtime::thread_storage::size()));
	qos::runtime::thread_storage::use(qos::runtime::thread_storage::make(
		reinterpret_cast<std::uintptr_t>(thread_block) + qos::runtime::thread_storage::size()).thread_pointer);
	qos::runtime::stack_protector::start(*block);
	qos::runtime::crt0::detail::argument_block = block;
	qos::runtime::crt0::detail::userenv_group = userenv::join(block->parent);
	qos::posix::environment::load();
	qos::runtime::crt0::detail::run_constructors(__preinit_array_start, __preinit_array_end);
	qos::runtime::crt0::detail::run_library_constructors(*block);
	qos::runtime::crt0::detail::run_constructors(__init_array_start, __init_array_end);
	const std::uint32_t count = block->count < qos::arguments::MAX_COUNT ? block->count : qos::arguments::MAX_COUNT;
	const auto *list = reinterpret_cast<const qos::arguments::Argument *>(block->list);
	char *argv[qos::arguments::MAX_COUNT + 2];
	argv[0] = reinterpret_cast<char *>(block->name.data);
	for (std::uint32_t i = 0; i < count; ++i) {
		argv[i + 1] = reinterpret_cast<char *>(list[i].data);
	}
	argv[count + 1] = nullptr;
	qos::runtime::exit(static_cast<std::uint32_t>(main_with_arguments(static_cast<int>(count + 1), argv, environ)));
}

namespace qos::runtime {

void exit(const std::uint32_t code)
{
	std::exit(static_cast<int>(code));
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

std::uint32_t program_number()
{
	return system_call(syscall::PROGRAM);
}

std::uint32_t parent()
{
	const auto *block = crt0::detail::argument_block;
	return block != nullptr ? block->parent : 0;
}

std::uint32_t group()
{
	const auto *block = crt0::detail::argument_block;
	return block != nullptr ? block->group : 9;	// without a block: the least privileged
}

userenv::Group userenv_group()
{
	return crt0::detail::userenv_group;
}

std::string_view program_name()
{
	const auto *block = crt0::detail::argument_block;
	return block != nullptr ? std::string_view{reinterpret_cast<const char *>(block->name.data), block->name.size}
				: std::string_view{};
}

} // namespace qos::runtime
