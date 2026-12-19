// The C++ runtime of modules, linked into every one (link_module in
// tools/build_lib.sh): operator new and delete on the kernel heap (QKernel's
// module memory, qos/modules/memory.h), so modules use std::string,
// std::vector and the like; static objects with destructors (__cxa_atexit,
// __dso_handle: QKernel runs the module's constructors when it loads it and
// its destructors when it unloads it, qos/kernel/module.h); and the
// std::__throw_* functions libstdc++'s headers call instead of throwing
// (modules are built without exceptions): each says what went wrong
// (debug::print) and stops the processor with ud2, which QKernel reports as
// #UD. So does a failed new.
#include "qos/modules/debug.h"
#include "qos/modules/memory.h"

#include <bits/functexcept.h>
#include <cstddef>
#include <cstdint>
#include <new>
#include <string_view>

using namespace std::literals;

namespace qos::module_runtime::detail {

constexpr std::size_t ALIGNMENT = 16;	// what memory::allocate gives

[[noreturn]] void fail(const std::string_view what, const char *detail = nullptr)
{
	debug::print("module: "sv);
	debug::print(what);
	if (detail != nullptr) {
		debug::print(": "sv);
		debug::print(detail);
	}
	debug::print("\n"sv);
	__builtin_trap();
}

void *allocate(const std::size_t size)
{
	const auto block = memory::allocate(size == 0 ? 1 : static_cast<std::uint32_t>(size));
	return reinterpret_cast<void *>(block);
}

void *allocate_or_fail(const std::size_t size)
{
	void *block = allocate(size);
	if (block == nullptr) {
		fail("out of memory"sv);
	}
	return block;
}

void *allocate_aligned(const std::size_t size, const std::align_val_t alignment)
{
	if (static_cast<std::size_t>(alignment) > ALIGNMENT) {
		fail("alignment beyond 16 bytes"sv);
	}
	return allocate_or_fail(size);
}

void release(void *block)
{
	memory::free(reinterpret_cast<std::uintptr_t>(block));
}

} // namespace qos::module_runtime::detail

namespace detail = qos::module_runtime::detail;

void *operator new(const std::size_t size)
{
	return detail::allocate_or_fail(size);
}

void *operator new[](const std::size_t size)
{
	return detail::allocate_or_fail(size);
}

void *operator new(const std::size_t size, const std::nothrow_t &) noexcept
{
	return detail::allocate(size);
}

void *operator new[](const std::size_t size, const std::nothrow_t &) noexcept
{
	return detail::allocate(size);
}

void *operator new(const std::size_t size, const std::align_val_t alignment)
{
	return detail::allocate_aligned(size, alignment);
}

void *operator new[](const std::size_t size, const std::align_val_t alignment)
{
	return detail::allocate_aligned(size, alignment);
}

void operator delete(void *block) noexcept
{
	detail::release(block);
}

void operator delete[](void *block) noexcept
{
	detail::release(block);
}

void operator delete(void *block, std::size_t) noexcept
{
	detail::release(block);
}

void operator delete[](void *block, std::size_t) noexcept
{
	detail::release(block);
}

void operator delete(void *block, std::align_val_t) noexcept
{
	detail::release(block);
}

void operator delete[](void *block, std::align_val_t) noexcept
{
	detail::release(block);
}

void operator delete(void *block, std::size_t, std::align_val_t) noexcept
{
	detail::release(block);
}

void operator delete[](void *block, std::size_t, std::align_val_t) noexcept
{
	detail::release(block);
}

namespace std {

void __throw_bad_exception() { detail::fail("std::bad_exception"sv); }
void __throw_bad_alloc() { detail::fail("std::bad_alloc"sv); }
void __throw_bad_array_new_length() { detail::fail("std::bad_array_new_length"sv); }
void __throw_bad_cast() { detail::fail("std::bad_cast"sv); }
void __throw_bad_typeid() { detail::fail("std::bad_typeid"sv); }
void __throw_logic_error(const char *what) { detail::fail("std::logic_error"sv, what); }
void __throw_domain_error(const char *what) { detail::fail("std::domain_error"sv, what); }
void __throw_invalid_argument(const char *what) { detail::fail("std::invalid_argument"sv, what); }
void __throw_length_error(const char *what) { detail::fail("std::length_error"sv, what); }
void __throw_out_of_range(const char *what) { detail::fail("std::out_of_range"sv, what); }
void __throw_out_of_range_fmt(const char *what, ...) { detail::fail("std::out_of_range"sv, what); }	// as it is
void __throw_runtime_error(const char *what) { detail::fail("std::runtime_error"sv, what); }
void __throw_range_error(const char *what) { detail::fail("std::range_error"sv, what); }
void __throw_overflow_error(const char *what) { detail::fail("std::overflow_error"sv, what); }
void __throw_underflow_error(const char *what) { detail::fail("std::underflow_error"sv, what); }
void __throw_ios_failure(const char *what) { detail::fail("std::ios_base::failure"sv, what); }
void __throw_ios_failure(const char *what, int) { detail::fail("std::ios_base::failure"sv, what); }
void __throw_system_error(int) { detail::fail("std::system_error"sv); }
void __throw_future_error(int) { detail::fail("std::future_error"sv); }
void __throw_bad_function_call() { detail::fail("std::bad_function_call"sv); }

} // namespace std

// Static objects' destructors: the constructors record them with
// __cxa_atexit; the module's destructor array runs them, the last first
namespace qos::module_runtime::detail {

struct ExitFunction {
	void (*function)(void *);
	void *argument;
	ExitFunction *next;
};
constinit ExitFunction *exit_functions = nullptr;	// the last recorded first

[[gnu::destructor]] void run_exit_functions()
{
	while (exit_functions != nullptr) {
		auto *const done = exit_functions;
		exit_functions = done->next;
		done->function(done->argument);
		delete done;
	}
}

} // namespace qos::module_runtime::detail

extern "C" {

// This module's handle (each module has its own: the runtime is linked into each)
[[gnu::visibility("hidden")]] void *__dso_handle = &__dso_handle;

int __cxa_atexit(void (*function)(void *), void *argument, void *)
{
	namespace detail = qos::module_runtime::detail;
	auto *const recorded = new (std::nothrow) detail::ExitFunction{function, argument, detail::exit_functions};
	if (recorded == nullptr) {
		return -1;
	}
	detail::exit_functions = recorded;
	return 0;
}

}
