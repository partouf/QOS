# Starting the other cores, explained from scratch

This explains what milestone 1 of `Docs/SMP.md` does, without assuming
you know anything about processors, interrupts or boot code. The code is
in `Src/cpp/kernel/processors/smp.cpp` (the kernel side) and `Src/Root/ap_start.asm`
(what a woken core runs first).

## 1. A computer with several cores

A **core** is one complete processor: it reads instructions from memory
and executes them, one after another. A computer with 4 cores can do 4
things at the same moment. All cores share the same memory: if one core
writes a number somewhere, the others can read it there.

When you switch the computer on, **only one core runs**. It is called the
**BSP** (bootstrap processor, "the one that boots"). The firmware (the
BIOS) runs on it, then the boot sector, stage 1, stage 2 and QKernel.
At first QOS only used that one core.

The other cores are called **APs** (application processors). After
power-on they are **asleep**: they don't execute anything. They wait for
one specific message, and nothing else wakes them.

So "starting the other cores" means: the BSP has to wake each AP, and tell
it what to run.

## 2. How one core talks to another

Every core has a small helper chip built in, the **local APIC**
(Advanced Programmable Interrupt Controller). For this story you only
need one of its jobs: **it can send short messages to other cores**. Each
core has a number for this, its **APIC ID** (0, 1, 2, 3 on QEMU with 4
cores). Sending works like writing a letter:

1. write the receiver's APIC ID into one register (`ICR_HIGH`, the
   envelope),
2. write the kind of message into another register (`ICR_LOW`, the
   letter); writing it sends it.

(A **register** here is a location that looks like memory, but writing
to it makes the chip do something.) In QOS, `apic::send_init` and
`apic::send_startup` do exactly these two writes.

Waking a core takes two kinds of message:

- **INIT**: "reset yourself and get ready". After INIT the AP waits for
  the next message.
- **STARTUP** (also called SIPI): "start running now, at this address".
  The message carries one byte, the **vector**; the AP starts at memory
  address `vector × 4096`. QOS sends vector `0x08`, so the AP starts at
  address `0x8000`.

The official recipe (Intel's specification) says: send INIT, wait 10
milliseconds, send STARTUP, wait 200 microseconds, send STARTUP a second
time (older machines sometimes miss the first). The waits give the
hardware time to react. QOS times them with the **PIT**, an old timer
chip that counts down at a known speed (1,193,182 steps per second, so
11,932 steps are 10 ms).

## 3. Why the AP needs a "trampoline"

An AP that receives STARTUP wakes up in the same state the BSP was in at
power-on, many seconds earlier: **16-bit real mode**. That is the
processor's oldest, most limited mode (from 1978's 8086): it can only
reach the first megabyte of memory, has no memory protection and no
paging. QKernel, on the other hand, is 32-bit code (in the 64-bit image
64-bit code, one more switch: step 5 below) that needs
**protected mode** (the 32-bit mode with segments and protection) and
**paging** (QKernel's address translation, with its page tables). The AP
can't jump into QKernel directly: it would not understand the code.

So the AP first runs a small piece of code that switches it, step by step,
into the same mode QKernel uses. Because it bounces the core from the old
mode into the new one, this code is called a **trampoline**. It has to
lie below 1MB (real mode can't reach further) at an address that is a
multiple of 4096 (the STARTUP message can only express those). QOS puts
it at `0x8000`.

The BSP did the same switches long ago, during boot (stage 1 switched to
protected mode, QKernel turned paging on). The trampoline repeats them for
the AP, in a few dozen instructions.

## 4. The note on the fridge: the parameter block

The trampoline needs some facts that only the BSP knows:

- where QKernel's **GDT** is (the table that defines the segments; the AP
  must use the same one),
- the value for **CR3** (the address of QKernel's page directory, so the
  AP translates addresses the same way),
- which **stack** to use (every core needs its own: a stack is the
  scratch memory a running function uses, and two cores on one stack would
  overwrite each other's data),
- its **CPU number** (1, 2, 3; the BSP is 0),
- the address of the C++ function to call: **`ap_main`**.

Before waking an AP, the BSP writes these into a small fixed place in
memory, the **parameter block** at `0x8F00` (in the same 4KB page as the
trampoline, after its code). The trampoline reads them from there. Think
of a note on the fridge for someone who comes home later.

The block also has a **progress** field that works the other way: the AP
writes a number there after each step (1, 2, 3, 4). If an AP gets stuck,
the BSP can read how far it got.

## 5. What happens, step by step

### On the BSP, once

`start_application_processors()`:

1. copies the trampoline (it is built into QKernel's file) to `0x8000`,
2. writes the GDT's location and CR3 into the parameter block,
3. goes through the list of cores the firmware describes (the **MADT**,
   an ACPI table listing every core and its APIC ID), skipping itself,
   and calls `start_processor` for each one.

### On the BSP, for each AP: `start_processor(apic_id)`

1. **Get a stack** for the AP (`stacks::allocate`: 4 pages of memory, with
   an unmapped page below it, so running off the end is caught instead of
   silently damaging other memory). No memory: give up.
2. **Write the note**: the stack's top, the CPU number, `ap_main`'s
   address, progress = 0.
3. **Send INIT** to that APIC ID. Wait 10 ms.
4. **Send STARTUP** with vector `0x08`. Wait 200 µs.
5. If the AP hasn't moved yet (progress still 0), **send STARTUP again**,
   as the recipe says. If it already moved, a second STARTUP isn't needed.
6. **Wait for the AP to say "I'm here"**: check the state in its entry of the
   table of processors up to 10 times, 10 ms apart (100 ms in total).
7. Return whether it arrived. If not, the caller prints how far it got:
   "APIC 0x02: didn't start, got to step 0x00".

The APs are woken **one after another**, never at the same time. That is
why one note on the fridge is enough: by the time the next AP is woken,
the previous one has read everything it needed.

### On the AP: the trampoline (`ap_start.asm`)

It starts at `0x8000` in 16-bit real mode:

1. Switch off interrupts (nothing may disturb it now). Write progress 1.
2. Load QKernel's GDT, from the address in the note. One detail: the GDT
   lies above 1MB, and a plain 16-bit instruction can only give a 24-bit
   address; the instruction gets a prefix (`o32`) to take the full 32 bits.
3. Switch on protected mode (a bit in the control register **CR0**), and
   jump into the 32-bit part of the trampoline. Now it runs 32-bit code.
4. Load the segment registers as QKernel uses them. Write progress 2.
5. Set the CR4 and EFER bits (PAE and no-execute, which the page tables use),
   load CR3 from the note and switch on paging (more bits in CR0). Now
   addresses are translated exactly as for QKernel. Write progress 3. (In the
   64-bit image the EFER bits hold `LME`, so paging also switches on long
   mode; a jump to a 64-bit code segment then starts 64-bit code.)
6. Load the stack pointer from the note, put the CPU number where a C++
   function expects its first argument, write progress 4, and **call
   `ap_main`**. (In the 64-bit image QKernel runs in the top 2GB: the note
   holds `ap_main`'s address in 32 bits, which the trampoline sign-extends,
   and the GDT's physical address, as paging is still off when it loads it.)

### On the AP: `ap_main(cpu)`, in C++

1. Load the IDT and its own GDT, switch its local APIC on, and set the state
   in its entry to "running". The BSP, which is checking it, now knows the AP
   arrived. (This works because all cores share memory.)
2. Wait for work (`cpu::serve`): sleep until the BSP wakes it with something
   to run.

### Back on the BSP

After all APs, `print_status()` prints "CPUs: 0x04 of 0x04 started": 4
cores run (or ran) QKernel code, of the 4 the firmware listed. Then the
boot goes on as before, on the BSP only.

## 6. A picture of the whole thing

```mermaid
sequenceDiagram
    participant BSP as BSP (core 0)
    participant Block as note at 0x8F00
    participant AP as AP (core 1)

    BSP->>Block: GDT, CR3, stack, CPU number, ap_main
    BSP->>AP: INIT (get ready)
    Note over BSP: wait 10 ms
    BSP->>AP: STARTUP 0x08 (start at 0x8000)
    Note over AP: real mode at 0x8000
    AP->>Block: read GDT, progress 1
    Note over AP: protected mode
    AP->>Block: progress 2, read CR3
    Note over AP: paging on
    AP->>Block: progress 3, read stack and CPU number
    AP->>Block: progress 4
    Note over AP: ap_main(1) in C++
    AP->>BSP: state = running
    Note over AP: waits for work
    Note over BSP: next AP, then "CPUs: 0x04 of 0x04 started"
```

## 7. What came after

In milestone 1 the APs only arrived and went to sleep. Since then (milestones
2 and 3 in `Docs/SMP.md`) each core can find out who it is, and the BSP hands
an AP a function to run: the programs run there.

## Words used

| Word | Meaning here |
|---|---|
| core | one processor that executes instructions; a computer can have several |
| BSP | the core that runs from power-on and boots the system (core 0) |
| AP | every other core; asleep until woken |
| local APIC | a helper built into each core; among other things it sends messages to other cores |
| APIC ID | a core's number for those messages |
| INIT, STARTUP | the two messages that wake an AP: "get ready", "start at this address" |
| real mode | the processor's oldest 16-bit mode, the state every core starts in |
| protected mode | the 32-bit mode QKernel runs in |
| paging | address translation through page tables; QKernel uses it |
| GDT | the table that defines the memory segments; each core gets one of its own; an AP starts with the BSP's |
| CR0, CR3 | control registers: CR0 switches the modes on, CR3 holds the page directory's address |
| stack | a core's scratch memory for running functions; every core needs its own |
| trampoline | the small piece of code that takes an AP from real mode to where QKernel's code can run |
| PIT | an old timer chip, used here to wait exact amounts of time |
| MADT | a table from the firmware (ACPI) that lists the cores and their APIC IDs |
