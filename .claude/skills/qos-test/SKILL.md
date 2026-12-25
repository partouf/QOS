---
name: qos-test
description: Test a change to QOS (kernel, module, program, boot code) by building the right part, booting it in QEMU and reading the output; also how to find the cause of a CPU exception or triple fault. Use after every change, before reporting it as done.
---

# Testing a QOS change

1. **Build** what changed (CLAUDE.md, "Which build"): `./build.sh PART...` for modules (`startup` included), programs, QKernel and data, `./compile.sh` only for everything else. Never `./compile.sh` to put temporary test code in or take it out, or to get a fresh image: `./build.sh PART`, and `Output/reference/` (below). A build error stops the script; fix it before booting.

2. **Decide what has to run.** The boot runs `mods/startup`, which starts the system's programs. To run something else, put temporary `programs::run(...)` lines into `Src/modules/startup/startup_module.cpp` and `./build.sh startup`:
   ```cpp
   programs::run(programs::IfNoFreeCore::DONT_RUN, "data/test/evtest"sv);
   programs::run(programs::IfNoFreeCore::DONT_RUN, "bin/ls"sv, {"etc"sv});
   programs::run(programs::IfNoFreeCore::DONT_RUN, "bin/cat"sv, {}, {.in = "etc/motd.txt"sv});
   ```
   Test programs (`data/test/...`) are only on the test disk: after `./build.sh`, run `tools/make_test_disk.sh` (it copies the QOS part from `Output/qos.img`; `build.sh` only does that itself for programs on the data partition, not for `startup`, modules or QKernel) and boot with `IMG=Output/test.img`.

   Kernel-only checks (no program) go temporarily into `kernel_main`. Keep a copy of the file in the scratchpad and put it back afterwards.

3. **Boot without a window** and read the serial log (it has everything printed from stage 2 on):
   ```sh
   # QOS_64=1 in front of build.sh, make_test_disk.sh and run.sh: the 64-bit image (qos64.img, test64.img, parts in Output/x86_64)
   WAIT=5 ./run.sh --headless "$SCRATCH/out.ppm" > /dev/null
   tr -d '\r' < serial.log | grep -E "exited|EXCEPTION|UNEXPECTED|your text"
   ```
   - `./run.sh` boots the image as an IDE disk (the only supported way: QKernel loads modules and programs from the disk). Programs that write files (`fs::write`, `bin/motd`'s counter, `data/test/fstest`) change `Output/qos.img`; boot a copy (`IMG=copy.img`) to keep it fresh. `data/test/fstest` needs a fresh image, and nothing else writing `etc/motd.txt` at the same time (`bin/motd`).
   - **A fresh image without a full build:** every `./compile.sh` keeps a copy of the image in `Output/reference/`. Start again from it with `cp Output/reference/qos.img Output/`, then `./build.sh PART` for what changed since. A full build with temporary test code in it: `TEST_BUILD=1 ./compile.sh`, so the reference stays clean.
   - `KEYS="h i ret"` types keys before the screenshot (`spc`, `backspace`, `esc`, `shift-a`: QEMU `sendkey` names), e.g. into the shell; `SMP=2` and `CPU=qemu64,-apic` set the processors and the CPU model (default: the host's); other QEMU arguments go after the options.
   - "no screenshot: QEMU stopped early" is usually a triple fault.
   - Test programs report their own result: `evtest: 0x21 checks, 0x00 failed`, `fstest: 0x24 checks, 0x00 failed`. Run `evtest` twice in a row to check that a program's topics are removed when it ends.

4. **Test images without rebuilding:** `Output/qosfs/qosfs copy.img rm mods/fs`, `... put file etc/name`, `... cat etc/motd.txt`, `... check`.

5. **Take the temporary code out** (the boot output stays a short status, not a test suite), rebuild that part, boot once more, and report what was tested and the result (failures with their output).

## When it crashes

- A white-on-red `EXCEPTION <vector> <name> ERR <code> AT <cs>:<eip>` line: look the address up in `Output/<part>.lst` (`qkernel`, `corestg2`, a program or module name; modules are relocated: subtract the base address the boot printed, "fs at 0xE0812000"). `AT 001B:...` is ring 3. A page fault also prints CR2; error code bits: 0 = protection, 1 = write, 2 = user, 4 = instruction fetch.
- `UNEXPECTED IRQ, vector 0x..`: an interrupt without a handler (`Src/cpp/kernel/interrupts/irq.cpp`).
- A triple fault (QEMU stops): run with `--gdb` and in gdb `set architecture i386`, `target remote :1234`, `symbol-file Output/qkernel.elf`, `hbreak kernel_main`, `c`. Under TCG (no KVM, QEMU by hand) `-d int -D qemu.log` logs every exception (`check_exception`); TCG doesn't check segment limits, so test GDT changes under KVM.
- More: `Docs/Running.md`.
