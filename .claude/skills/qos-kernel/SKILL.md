---
name: qos-kernel
description: How to work on QKernel, the kernel of QOS - the perspective to work from, what matters, what to do and not to do, and which changes need a decision from the user first. Use before designing or changing anything in Src/cpp/kernel or qos/kernel (memory, processors, scheduling, system calls, interrupts, events, loading), or a QKernel module's interface.
---

# Working on QKernel

## The design is the user's

QKernel is the way it is because the user chose it, usually from several options that were laid out. What looks like a limitation is often a choice. So:

- **No fundamental change without a new choice by the user.** Fundamental is what other code or the user's idea of the system rests on: the model below, what runs on which processor, how programs are scheduled, the privilege line, the memory layout, the system call convention, what a module or a program may do, what the kernel promises or leaves to its caller.
- Before you change something, find out whether it was chosen: the subject's document in `Docs/` (CLAUDE.md has the table), the header's comment, `git log -S`.
- **If the work seems to need such a change, stop before building it.** Say what it runs into, give the options with what each costs and what tells them apart, and let the user choose. Don't present one as decided, and don't build it "for now" or behind a switch.
- A choice holds until the user makes another. Don't bring up a rejected alternative again as an improvement, and don't work around a choice in code.
- A request to fix or add something is not permission to change the design along the way. A bug fix, or an addition within the design, needs no permission: do it.
- After a new choice, write it into the subject's document, with why.

## The perspective

QOS is an RTOS: a program gets a core and keeps it. Think from that, not from Linux or another general-purpose system; "that is how Unix does it" is no argument here.

- **The boot processor does the kernel's work, the other processors run programs.** Programs never run on the boot processor, however few cores there are.
- **System calls are carried out on the boot processor**, handed over by the program's core. One stays on the caller's core only for a reason that can be stated (it acts on that core itself, or only reads).
- **Cooperative.** A program runs until it gives way, also on a shared core. One that never rests blocks that core: the program is wrong, not the kernel. No preemption, time slices or watchdogs.
- **The kernel tries once and says what happened.** It doesn't retry, wait for something to come free or decide for the caller; the program or its library does. Asking for a state is answered at once.
- **Small kernel.** What can be a module or a library in a program is not in QKernel. Compatibility with POSIX or Linux belongs in libposix and `bin/linux`, and doesn't shape QKernel's interfaces.
- **Ring 0 is trusted, ring 3 not at all.** A mistake in ring 0 stops a core or the machine, so clear and checkable beats clever.

## What to watch

For every function you write or change, know: which processor runs it, with interrupts on or off, in which address space, with which locks held, and who else can reach the same data at that moment.

- **Locks:** each subsystem locks its own state, as briefly as it can. `qos::SpinLock::Hold` when other processors reach it, `qos::interrupts::Off` when only a handler on this processor does. Locks aren't re-entrant. Never wait, rest, or call into something that may, while holding one. When two are needed, always in the same order, written down where they are declared.
- **Interrupt handlers** are short and never wait; the work goes elsewhere (an event, the boot processor's loop).
- **What a program passes** is a claim. Check addresses with `paging::user_readable`/`user_writable`, and check that a number is the caller's to use. Copy what you check and then use only the copy: another thread can change the original. Watch for overflow in address + length.
- **Memory:** a frame isn't reachable until it is mapped; programs' frames may lie above 4GB, so pass frame numbers, not 32-bit physical addresses. Only the boot processor unmaps in the kernel's part (there is no TLB shootdown). Data is never executable, except in a program signed for a JIT (`Docs/Signing.md`).
- **Everything taken is given back** on every path: a failure halfway, a program that ends or is ended in the middle of a call. Test that path too.
- **Running out** (memory, slots, cores) is a result to return, not a reason to halt.
- **Waiting** goes through `qos::tasks` (`rest`, `Waiter`), so that a shared core can run the others; never a bare spin on something that may take long.

## Do

- Read the part's section in `Docs/Kernel.md` and its header first: the headers explain the why.
- Follow the layout there is: `qos/kernel/NAME.h` declares and explains, `Src/cpp/kernel/AREA/NAME.cpp` defines (`AREA`: the subfolder of what it belongs to, `memory/`, `processors/`, `interrupts/`, `time/`, `programs/`, `loading/`, `syscalls/`, ...; the headers stay flat), namespace `qos::NAME`, functions `QOS_CALL`. What modules or programs call goes through a QKernel module: `Src/cpp/kernel/modules/NAME_module.cpp` with only the exports, interface in `qos/modules/NAME.h`.
- Globals constant-initialised (`constinit` has the compiler check it): nothing runs constructors.
- Typed values and named results instead of bare numbers; casts only at the edge.
- Trace a crash or a failure to its cause, also one that was there before your change.
- Update the header's comment and the document with the code.

## Don't

- Use inline asm when there is any other way. First C++, a function QOS already has (`qos/io.h`, `qos/interrupts.h`, ...), `std::atomic_ref` or a compiler builtin. Only what none of them can express (a privileged instruction, a control register) is asm: as few instructions as possible, in one small named function with typed arguments and exact constraints and clobbers, which the rest calls. Speed or size is no reason.
- Use the x87, SSE or a 64-bit `std::atomic` outside `qos::fpu` (`qos/kernel/atomic64.h`).
- Put one lock around a whole subsystem, or add one "to be safe" without saying what it guards.
- Hide a race with a delay, a retry or a larger number.
- Rely on the order in which processors happen to do things in QEMU; real machines differ.
- Add an abstraction, option or fallback nobody asked for.
- Leave test code or extra boot output behind.

## A system call

First ask whether it has to be one: an export of a module is the usual way to offer something to programs. A new system call that the user didn't ask for is a choice to put to them.

1. Number (from `syscall::FIRST` on; below are Linux's), arguments and results in `qos/abi/syscall.h`, described there. Inputs and outputs separate: a request struct is only read, results go through pointers of their own.
2. The case in `syscall::carry_out` (`Src/cpp/kernel/syscalls/syscall.cpp`), and its handler in `syscalls/detail/` (the file of its area, `event_calls.cpp`, `program_calls.cpp`, ...; declared in `calls.h`), which checks and converts; the work goes into the subsystem it belongs to.
3. Only with a reason: `stays_on_caller`.
4. The wrapper for programs in `qos/runtime/` and `Src/user/runtime/`.
5. A new call leaves `syscall::VERSION` alone. Changing one so that existing programs break is a choice for the user; it takes raising `syscall::VERSION` and the same number in `Src/user/user.ld` (the note in every program, `qos/abi/program_note.h`; QKernel refuses others), and rebuilding every program, the ports too.

## Build and test

Which build: CLAUDE.md. Testing, and finding an exception's cause: skill `qos-test`. For kernel work also:

- Boot with several processors and with two (`SMP=2`): with two, the only core for programs is the shared one, and programs that want a core of their own don't run.
- Paging or memory: also a `QOS_PAE=0` build, and more than 4GB (`-m 6144`) when frames are involved. Build the normal one again afterwards.
- Segments and descriptors: under KVM, not TCG.
- Run the test program of the part you touched, and one that ends a program in the middle of it.
- Report what was run and what wasn't.
