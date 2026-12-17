---
name: qos-new-module
description: Add a new ring 0 module to QOS (a file in mods/ with exports that programs or other modules call), or add an export to an existing one. Use when creating a module, its interface header or a new export.
---

# Adding a QOS module

Background: `Docs/Modules.md` (the export ABI, loading, every existing module).

1. **Interface** `Src/cpp/include/qos/modules/NAME.h`: plain C++ (only standard headers, nothing from `qos/`), namespace `NAME`, declarations only, with a comment per function (`NAME::f(args) -> result`). Parameter types an export can take: `bool`, `char`, integers up to 32 bits, enums of up to 32 bits declared in the module's namespace (handles: `enum class Disk : std::uint32_t {};`), `std::string_view`, `std::span<char>` (a buffer the export fills), `std::span<const char>` (one it reads), `std::span<std::byte>` and `std::span<const std::byte>` for binary data; at most 8 argument words (a view or span is 2). Structs travel as `std::span<char>` of exactly `sizeof`, with an `inline` overload taking the struct (see `acpi.h`, `fs.h`).

2. **Module** `Src/modules/NAME/NAME_module.cpp` (testmod is the smallest example):
   ```cpp
   #include "qos/modules/NAME.h"
   #include "qos/abi/module_api.h"

   std::uint32_t NAME::f(const std::uint32_t a) { ... }	// defines the declared function

   namespace NAME::detail {
   constexpr qos::module_api::Export EXPORTS[] = {
   	qos::module_api::export_function<NAME::f>("f"),	// 2nd argument: who may call it (MODULES_ONLY, up_to_group(...): qos/abi/module_api.h); none: every program
   };
   } // namespace NAME::detail

   QOS_MODULE("NAME", NAME::detail::EXPORTS, init);	// std::uint32_t init(const qos::module_api::Environment &): 0 = ok, else refused; or nullptr
   ```
   This file holds only the exports, their table, `init` and the conversions between the ABI and the module's own types (handles to indices, structs copied in and out of the callers' spans, results encoded). The module's code goes into files of its own named for what they do (`disk.cpp` with `disk.h`, namespace `NAME::disk`), working with typed values; per-file helpers go into that namespace's `detail`. No global constructors (nothing runs them): construct objects with placement `new` in `init()`. Ring 0 code: a bug crashes the kernel.

3. **Imports** from other modules: include their interface and link against their import library. **Build list** in `tools/build_lib.sh`: add NAME to `MODULES` after every module it imports from, and a case to `build_module`:
   ```sh
   NAME) LINK_EXTRA="$imports Output/libfs.so Output/libevents.so" link_module NAME Src/modules/NAME ;;
   ```
   QKernel's own modules (`KERNEL_MODULES`) have import libraries too. If programs should call it, add NAME to `QOS_LINK_DEPENDS`'s list in `cmake/qos-toolchain.cmake`; a program that calls it links it by name: `target_link_libraries(PROGRAM PRIVATE NAME)` in its `CMakeLists.txt` (`-lNAME`).

4. **Build and test:** `./build.sh NAME` (a new file is put into the images; QKernel installs everything in `mods/` at boot, dependencies sorted by retrying). The boot prints "NAME at 0x..., NN exports registered" or why not. Then use it from a program or module and test (skill `qos-test`). `bin/lsmod NAME` lists its exports.

5. **Document** it in `Docs/Modules.md` (and a line in CLAUDE.md only if it changes a rule).
