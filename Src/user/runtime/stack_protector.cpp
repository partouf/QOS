// The stack protector (programs are compiled with -fstack-protector-strong,
// tools/make_toolchain.sh): the canary every protected function puts
// below its return address and checks before returning, and what happens
// when the check fails. Defined here rather than taken from picolibc,
// whose failure path (puts, abort) pulls stdio and signals into every
// program. The program ends at once, with no atexit handlers or
// destructors: its stack has been overwritten, so nothing more of it runs.
//
// No LTO object (tools/build_lib.sh), as crt0 isn't: the compiler adds the
// calls to __stack_chk_fail after link-time optimisation has chosen what to
// keep, so it must be ordinary code, pulled in by crt0 from the start
// (stack_protector::start), with what it calls.
#include "qos/abi/arguments.h"
#include "qos/abi/syscall.h"
#include "qos/runtime/stream.h"
#include "qos/runtime/system_call.h"

#include <cstdint>
#include <string_view>

using namespace std::literals;

// A terminator canary (a zero byte, a line feed, 0xFF: string copies stop
// at them) until the program's start replaces it with a random one
extern "C" {
std::uintptr_t __stack_chk_guard = 0xFF0A0000;
}

namespace qos::runtime::stack_protector {

// The canary for this program, from the random bytes QKernel put into its
// start block, before anything that checks it runs. Its lowest byte (the
// first in memory) stays zero, as glibc's: a string copy that runs over
// the end stops there and can't write the rest. Without random bytes (the
// generator had no seed) the terminator canary stays.
[[gnu::no_stack_protector]] void start(const qos::arguments::Block &block)
{
	const std::uintptr_t canary = block.random[0] & ~std::uintptr_t{0xFF};
	if (canary != 0) {
		__stack_chk_guard = canary;
	}
}

} // namespace qos::runtime::stack_protector

extern "C" [[noreturn]] void __stack_chk_fail()
{
	qos::runtime::stream::err().write("*** stack smashing detected ***: terminated\n"sv);
	for (;;) {
		qos::runtime::system_call(qos::syscall::EXIT, qos::syscall::ERROR);
	}
}
