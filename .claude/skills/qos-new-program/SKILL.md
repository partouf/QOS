---
name: qos-new-program
description: Add a new user program to QOS (an ELF file in bin/ that runs in ring 3), using streams, print, arguments and module exports. Use when creating a program or a test program.
---

# Adding a QOS program

Background: `Docs/UserPrograms.md` (the runtime, streams, print, arguments, `<filesystem>`, limits).

1. **Source** `Src/user/NAME/NAME.cpp` (`echo` and `cat` are small examples). Programs are hosted C++26 (`<string>`, `<vector>`, ... work; the C library's macros come along, so a name like `SIZE_WIDTH` can't be used):
   ```cpp
   #include "qos/runtime/program.h"	// arguments(), program_name(), exit(); also heap.h, events.h, module_call.h
   #include "qos/runtime/print.h"	// only if formatting with {fmt}; qos/runtime/stream.h for plain streams

   int main()	// or int main(int argc, char *argv[]), as in C
   {
   	for (const std::string_view argument : qos::runtime::arguments()) {
   		qos::runtime::println("{}", argument);
   	}
   	return 0;	// 0 = success, 1 = a name, file or module that doesn't exist
   }
   ```
   Output goes through `qos::runtime::stream::out()` / `err()` (or `print`/`println`), never `DEBUG_PRINT`. Files: `std::filesystem` (QOS's own, read-only listing), `qos::runtime::stream::File` or C's `<stdio.h>` (picolibc: `fopen`, `printf`, ...); module exports are called directly by including `qos/modules/NAME.h`, and the program links the module by name in its `CMakeLists.txt`: `target_link_libraries(NAME PRIVATE module)` (`fs` and `channels` come with the runtime; a missing one is an undefined reference). The C library is picolibc (`Docs/UserPrograms.md`); `malloc`/`new` have no size limit.

   **Where a call runs:** a module call normally runs on the program's own core, a system call normally on the boot processor. Some module calls are intentionally carried out on the boot processor too, or leave part of their work to it (the interface's comment says so): because only the boot processor may do it (changing page tables), so that slow work doesn't take the program's core (drawing, flushing a disk), or to do the work of many calls at once. The program waits for a call handed over, and on a shared core others run meanwhile. So don't assume that a call takes no longer than its work, that the core was kept during it, or that what it started (a picture drawn, a file on the medium) is finished when it returns; and don't move such a call to the caller's core to make a program faster.

2. **List:** add NAME to the list in `tools/build_lib.sh` for where it belongs (the comments there say which is which: the system's own programs, daemons, programs for the data partition, test programs; a test program never goes onto the QOS volume), and give it `Src/user/NAME/CMakeLists.txt` (`add_executable(NAME NAME.cpp)`: programs are built with CMake, every directory with one is a program), then `./build.sh NAME`.

3. **Run it:** temporarily in `Src/modules/startup/startup_module.cpp`, `programs::run(programs::IfNoFreeCore::DONT_RUN, "bin/NAME"sv, {"argument"sv});`, `./build.sh startup`, boot (skill `qos-test`; a test program is `data/test/NAME` and needs the test disk). QKernel prints "Running bin/NAME" and "bin/NAME exited with 0x...". If it is to run at boot for good, leave the line in.

4. **Document** it in `Docs/UserPrograms.md`.
