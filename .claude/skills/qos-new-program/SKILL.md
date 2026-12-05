---
name: qos-new-program
description: Add a new user program to QOS (an ELF file in bin/ that runs in ring 3), using streams, print, arguments and module exports. Use when creating a program or a test program.
---

# Adding a QOS program

Background: `Docs/UserPrograms.md` (the runtime, streams, print, arguments, `<filesystem>`, limits).

1. **Source** `Src/user/NAME/NAME.cpp` (`echo` and `cat` are small examples). Programs are hosted C++26 (`<string>`, `<vector>`, ... work; the C library's macros come along, so a name like `SIZE_WIDTH` can't be used):
   ```cpp
   #include "qos/user/user.h"
   #include "qos/user/print.h"	// only if formatting with {fmt}; qos/user/stream.h for plain streams

   int main()	// no parameters
   {
   	for (const std::string_view argument : qos::user::arguments()) {
   		qos::user::println("{}", argument);
   	}
   	return 0;	// 0 = success, 1 = a name, file or module that doesn't exist
   }
   ```
   Output goes through `qos::user::stream::out()` / `err()` (or `print`/`println`), never `DEBUG_PRINT`. Files: `std::filesystem` (QOS's own, read-only listing) or `qos::user::stream::File`; module exports are called directly by including `qos/modules/NAME.h`. One allocation is at most 4080 bytes.

2. **List:** add NAME to `PROGRAMS` in `tools/build_lib.sh` (and to `program_file` if its name in `bin` differs), then `./build.sh NAME`. QKernel reads programs from the disk through the module `fs`, so they only run when booted as an IDE disk (`--ide`).

3. **Run it:** temporarily in `Src/modules/startup/startup_module.cpp`, `programs::run(programs::IfNoFreeCore::DONT_RUN, "bin/NAME"sv, {"argument"sv});`, `./build.sh startup`, boot (skill `qos-test`). QKernel prints "Running bin/NAME" and "bin/NAME exited with 0x...". If it is to run at boot for good, leave the line in.

4. **Document** it in `Docs/UserPrograms.md`.
