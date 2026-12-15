// linux FILE [ARGUMENT...]: runs a static 32-bit Linux program
// (Docs/LinuxPrograms.md). The program gets a place in this program's
// address space (elf_file.h), a stack as Linux makes it (initial_stack.h)
// with the address of the entry point for its system calls
// (system_calls.h), and takes over: its exit is this program's. Exits with
// 126 if FILE can't be run, 127 if there is no such file.
#include "elf_file.h"
#include "files.h"
#include "initial_stack.h"

#include "qos/runtime/print.h"
#include "qos/runtime/program.h"
#include "qos/runtime/stream.h"

int main(int argc, char **argv)
{
	using namespace std::literals;
	if (argc < 2) {
		qos::runtime::println(qos::runtime::stream::err(), "usage: linux FILE [ARGUMENT...]");
		return 2;
	}
	const auto image = linux_layer::elf_file::load(argv[1]);
	if (!image) {
		qos::runtime::println(qos::runtime::stream::err(), "linux: {}: {}", argv[1], image.error());
		return image.error() == linux_layer::elf_file::NO_FILE ? 127 : 126;
	}
	linux_layer::files::set_program(argv[1]);
	linux_layer::initial_stack::enter(*image, {argv + 1, static_cast<std::size_t>(argc - 1)});
}
