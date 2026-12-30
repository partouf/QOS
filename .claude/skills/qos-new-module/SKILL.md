---
name: qos-new-module
description: Add a new ring 0 module to QOS (a file in mods/ with exports that programs or other modules call), or add an export to an existing one. Use when creating a module, its interface header or a new export.
---

# Adding a QOS module

Background: `Docs/Modules.md` (the export ABI, loading, every existing module).

1. **Interface** `Src/cpp/include/qos/modules/NAME.h`: plain C++ (only standard headers, nothing from `qos/`), namespace `NAME`, declarations only, with a comment per function (`NAME::f(args) -> result`). Parameter types an export can take: `bool`, `char`, integers up to 32 bits, enums of up to 32 bits declared in the module's namespace (handles: `enum class Disk : std::uint32_t {};`), `std::string_view`, `std::span<char>` (a buffer the export fills), `std::span<const char>` (one it reads), `std::span<std::byte>` and `std::span<const std::byte>` for binary data; at most 8 argument words (a view or span is 2). Structs travel as `std::span<char>` of exactly `sizeof`, with an `inline` overload taking the struct (see `acpi.h`, `fs.h`). An overload that does more than that conversion (a number into a `std::expected`) is only declared here and defined in `Src/cpp/interfaces/NAME.cpp`, built into the callers (see `netsockets`).

2. **Module** `Src/modules/NAME/NAME_module.cpp` (testmod is the smallest example):
   ```cpp
   #include "qos/modules/NAME.h"
   #include "qos/abi/module_api.h"

   std::uint32_t NAME::f(const std::uint32_t a) { ... }	// defines the declared function

   namespace NAME::detail {
   constexpr qos::module_api::Export EXPORTS[] = {
   	qos::module_api::export_function<NAME::f>("f"),	// 2nd argument: who may call it (MODULES_ONLY, up_to_clearance(...): qos/abi/module_api.h); none: every program
   };
   } // namespace NAME::detail

   QOS_MODULE("NAME", NAME::detail::EXPORTS, init);	// std::uint32_t init(const qos::module_api::Environment &): 0 = ok, else refused; or nullptr
   ```
   This file holds only the exports, their table, `init` and the conversions between the ABI and the module's own types (handles to indices, structs copied in and out of the callers' spans, results encoded). The module's code goes into files of its own named for what they do (`disk.cpp` with `disk.h`, namespace `NAME::disk`), working with typed values; per-file helpers go into that namespace's `detail`. QKernel runs global constructors before `init()` and destructors when the module is unloaded; what needs its imports or the hardware goes into `init()`. Ring 0 code: a bug crashes the kernel.

   A driver states its hardware with `QOS_HARDWARE` and matches with that table (`qos/abi/hardware.h`, `Docs/HardwareSupport.md`): it is a package of its own (`DRIVERS` in `tools/build_lib.sh`), not installed where its device is missing, so nothing that has to run on every machine may import it.

3. **Imports** from other modules: include their interface and link against their import library. **Build list** in `tools/build_lib.sh`: add NAME to `MODULES` after every module it imports from, and a case to `build_module`:
   ```sh
   NAME) LINK_EXTRA="$imports Output/libfs.so Output/libevents.so" link_module NAME Src/modules/NAME ;;
   ```
   QKernel's own modules (`KERNEL_MODULES`) have import libraries too. If programs should call it, add NAME to `QOS_LINK_DEPENDS`'s list in `cmake/qos-toolchain.cmake`; a program that calls it links it by name: `target_link_libraries(PROGRAM PRIVATE NAME)` in its `CMakeLists.txt` (`-lNAME`).

   **Which processor runs it:** an export runs on its caller's core, so several cores can be in it at once. Some work is intentionally done on the boot processor instead; leave it there, it is not an inefficiency to fix. Reasons to choose it:
   - **Only it may do it:** the kernel's work, such as changing a program's page tables or loading, is done in one place, so it needn't be safe on every core at once.
   - **The program's core is the program's:** slow work that the caller needn't wait for (a disk flush, drawing) would take time from the program, and on a shared core from the others there.
   - **Work for many calls at once:** however often programs write, the screen is drawn and the disk flushed a few times, not once per call.
   - **It must go on without a caller:** a sound buffer to look after, a key to act on, the picture of a program that ended.
   - **One owner:** what only the boot processor changes can't be changed by two cores at once.

   Reasons not to: it does one thing at a time, so long work there holds up every program's system calls (do it in parts), and handing over costs far more than a plain call. A short call that only reads, or works on the module's own state under its lock, stays on the caller's core. The ways to do it:
   - QKernel's own modules hand a call over with `qos::forwarded_calls::call` when only the boot processor may do the work (a program's page tables); the caller rests until it is done.
   - A loadable module can't hand a call over. What may happen after the call returns (drawing, writing back, polling a device) it leaves to the boot processor's loop, `uptime::in_background`; its rules, and those of `every_tick`, are in `qos/modules/uptime.h`.

   Say in the interface's comment when a call's work is done on the boot processor or after it returned. A new export that seems to need handing over from a loadable module is a choice for the user (skill `qos-kernel`).

4. **Build and test:** `./build.sh NAME` (a new file is put into the images; QKernel installs everything in `mods/` at boot, dependencies sorted by retrying). The boot prints "NAME at 0x..., NN exports registered" or why not. Then use it from a program or module and test (skill `qos-test`). `bin/lsmod NAME` lists its exports.

5. **Document** it in `Docs/Modules.md` (and a line in CLAUDE.md only if it changes a rule).
