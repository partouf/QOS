# Interrupts through the APIC: plan

QOS takes hardware interrupts through the local APIC and the I/O APIC, starting
with a timer tick and the keyboard. Each milestone below is small, ends in
something visible at boot, and leaves the system working if we stop there.

Status: all five milestones done (2026-12-04). `qos::acpi::read_madt` and
`qos::apic::init` find and map both APICs and print the boot line;
`qos::pic::init` remaps the 8259 to 0x20-0x2F and masks it; `qos::irq` has
returning stubs for 0x20-0x77 and 0xFF; `qos::apic::enable` switches the LAPIC
on and `self_test` takes one interrupt ("APIC: enabled, self-test ok");
`start_timer(100)` measures the LAPIC timer against PIT channel 2 (`qos::pit`)
and runs it periodic on 0x30, and the kernel runs with IF = 1 from there on
("timer: 100 Hz, LAPIC count 0x... per tick", "timer: 0x... ticks" at the end
of boot). Programs run with IF = 1 too, since the keyboard events.
`apic::route_isa_irq(1)` sends the keyboard through the I/O APIC to 0x41
(LINT0 masked), and `qos::keyboard` publishes the keys as events, also after
the boot: the boot processor then waits in `forwarded_calls::serve_forever`
with interrupts on.

## Where QOS stood before this plan

- Interrupts were off everywhere: IF = 0 in the kernel, and programs are
  entered with IF = 0 (`USERMODE_EFLAGS` in `Src/include/usermode.inc`). Disks
  are polled.
- The 8259 PIC still has the BIOS mapping: IRQ 0-7 would arrive on vectors
  8-15, on top of CPU exceptions.
- The BIOS (SeaBIOS) already enabled the local APIC in "virtual wire" mode: the
  8259 reaches the CPU through LINT0.
- The IDT has gates for exceptions 0-31 (`ISR_STUBS`), `INT 0x80` (system
  calls) and `INT 0x81` (module calls); `qos::idt::set_gate` installs more.
- System calls and module calls assume nothing runs in between. Their gates are
  interrupt gates (IF cleared on entry), which keeps that true.

## Milestones

| # | Milestone | Visible result | Changes behaviour? |
| --- | --- | --- | --- |
| 1 (done) | APIC found and described | One boot line: LAPIC address and version, I/O APIC address and inputs, number of CPUs | No: read-only |
| 2 (done) | 8259 out of the way | Remapped to vectors 0x20-0x2F and fully masked; boot unchanged | No: IF stays 0 |
| 3 (done) | First interrupt | LAPIC software-enabled with spurious and error vectors; a self-interrupt is taken and counted: "APIC: self-test ok" | Briefly IF = 1 |
| 4 (done) | Timer tick | LAPIC timer periodic at about 100 Hz, calibrated against the PIT; "timer: 100 Hz" and a tick count at the end of boot | Yes: IF = 1 in the kernel |
| 5 (done) | Keyboard | IRQ 1 through the I/O APIC; key presses show on screen | Yes |

Not goals of this plan: disk interrupts instead of polling, x2APIC,
TSC-deadline mode. Built since: the other processors (`SMP.md`), shared cores
(`Cooperative.md`), the HPET's counter (`Random.md`), interrupts for modules'
devices (MSI: QKernel's module `interrupts`, used by the network cards).

## What the machine reports

Measured with a temporary probe in `kernel_main` (QEMU with KVM, 128MB). The
probe is gone; milestone 1 makes it permanent in a cleaner form.

| What | QEMU default CPU | `-cpu host` | `-smp 2` |
| --- | --- | --- | --- |
| CPUID.1 EDX bit 9: local APIC | yes | yes | yes |
| CPUID.1 ECX bit 21: x2APIC | yes | yes | yes |
| CPUID.1 ECX bit 24: TSC-deadline timer | no | yes | no |
| CPUID.6 EAX bit 2: ARAT (timer runs in C-states) | unknown (max leaf 4) | yes | unknown |
| Initial APIC ID (CPUID.1 EBX[31:24]) | 0 | 0 | 0 |
| MSR `IA32_APIC_BASE` (0x1B) | `0xFEE00000`, BSP, enabled, xAPIC mode | same | same |
| LAPIC version (reg 0x30) | 0x14, 6 LVT entries | same | same |
| SVR (reg 0xF0) | 0x1FF: enabled, spurious vector 0xFF | same | same |
| LVT timer / error | masked | masked | masked |
| LINT0 / LINT1 | ExtINT (the 8259) / NMI | same | same |
| ACPI | RSDP at `0xF5290`, revision 0 (RSDT, 32-bit), tables at about 127MB: `FACP`, `APIC`, `HPET`, `WAET` | same | same |
| MADT: processors | 1 | 1 | 2 (APIC IDs 0, 1) |
| MADT: I/O APIC | ID 0 at `0xFEC00000`, GSI base 0 | same | same |
| I/O APIC (version register) | version 0x11, 24 inputs, all masked | same | same |
| MADT: `PCAT_COMPAT` (an 8259 is present) | yes | yes | yes |
| MADT: overrides | IRQ 0 -> GSI 2; IRQ 5, 9, 10, 11 level, active high (PCI) | same | same |
| MADT: other | one "LAPIC NMI" entry (type 4) | same | same |

The APIC timer's frequency is not reported (no CPUID leaf 0x15/0x16 in QEMU):
it has to be calibrated.

## What to map

Both APICs are memory-mapped, one 4KB page each, at physical addresses that
are not RAM. They go in the **kernel area** (`0xE0000000`-`0xE7000000`; in the
64-bit image `0xFFFFFFFFE0000000`-`0xFFFFFFFFE7000000`): its
page tables are shared by every address space, so the APICs are reachable
during system calls and module calls too.

| Page | Physical | Virtual | Flags |
| --- | --- | --- | --- |
| Local APIC | from `IA32_APIC_BASE` (`0xFEE00000`) | `SCRATCH_PAGE - 0x1000` | present, writable, PCD + PWT (uncached) |
| I/O APIC | from the MADT (`0xFEC00000`) | `SCRATCH_PAGE - 0x2000` | the same |

- `MODULE_AREA_END` moves down by those two pages (`qos/kernel/paging.h`), so modules
  can't be placed there.
- `paging::map` passes flags through; PCD (bit 4) and PWT (bit 3) get names in
  `qos/kernel/paging.h` (`CACHE_DISABLE`, `WRITE_THROUGH`).
- The I/O APIC is reached indirectly: write the register index to `IOREGSEL`
  (+0x00), then read or write `IOWIN` (+0x10). Redirection entry n is registers
  `0x10 + 2n` (low word) and `0x11 + 2n` (high word).
- ACPI tables are RAM above the 4MB that is mapped: read them once at boot
  through `SCRATCH_PAGE`, a page at a time (as the probe did).
- Not needed: x2APIC would use MSRs `0x800 + reg / 16` instead of the page;
  HPET has its own page (address in the `HPET` table).

## What to configure

**8259 PIC** (ports 0x20/0x21, 0xA0/0xA1): initialise with ICW1-ICW4 so IRQ
0-15 land on vectors 0x20-0x2F, then mask everything (OCW1 = 0xFF on both). A
masked 8259 can still deliver a spurious IRQ 7 or 15: those two vectors get a
handler that sends no EOI.

**Local APIC** (registers at the mapped page, 32-bit accesses only):

| Register | Offset | Set to |
| --- | --- | --- |
| Spurious (SVR) | 0xF0 | bit 8 (enable) + vector 0xFF |
| Task priority (TPR) | 0x80 | 0: accept everything |
| LVT error | 0x370 | vector 0x31; error status in ESR (0x280, write before read) |
| LVT timer | 0x320 | vector 0x30, periodic (bit 17) |
| Timer divide | 0x3E0 | divide by 16 |
| Timer initial count | 0x380 | the calibrated count for 10 ms |
| LINT0 | 0x350 | masked (bit 16) once the I/O APIC takes over: no ExtINT |
| LINT1 | 0x360 | NMI, as the BIOS left it |
| EOI | 0xB0 | write 0 at the end of every APIC interrupt (not the spurious one) |
| ICR | 0x300 / 0x310 | a self-interrupt for milestone 3 (shorthand "self", fixed, vector 0x32) |

**I/O APIC**: one 64-bit redirection entry per input (24): vector (bits 0-7),
delivery mode fixed (000), physical destination, polarity (bit 13), trigger
mode (bit 15), mask (bit 16), destination APIC ID (bits 56-63). Every input
stays masked except the ones a milestone needs. The MADT overrides decide the
GSI, polarity and trigger: IRQ 0 is GSI 2, ISA IRQs are edge and active high
unless overridden.

**Vectors**

| Vector | Use |
| --- | --- |
| 0x00-0x1F | CPU exceptions (as now) |
| 0x20-0x2F | 8259, masked: only spurious IRQ 7 / 15 can arrive |
| 0x30 | LAPIC timer |
| 0x31 | LAPIC error |
| 0x32 | self-test interrupt (milestone 3) |
| 0x33 | wakes a processor that halts (an IPI, or its LAPIC timer once: `apic::nap`) |
| 0x34 | a function on every processor (`run_on_all`) |
| 0x35 | ends a program asked to end |
| 0x36 | the time a program asked to be interrupted at (`INTERRUPT_AT`, `qos::program_alarm`): the AP's own timer |
| 0x40-0x57 | I/O APIC inputs, GSI 0-23 (keyboard: GSI 1 = 0x41) |
| 0x58-0x77 | devices' MSIs, each given to a module's handler (`qos/kernel/device_interrupts.h`) |
| 0x80 | system calls (as now) |
| 0x81 | module calls (as now) |
| 0xFF | LAPIC spurious |

## Steps

Each milestone in order; each is tested before the next starts.

1. **Find and describe** (milestone 1)
    - `Src/cpp/kernel/devices/acpi.cpp`, `qos/kernel/acpi.h`: find the RSDP (EBDA
      first 1KB, then `0xE0000`-`0xFFFFF`, 16-byte steps, checksum), walk the
      RSDT, find the MADT by signature and check its checksum; fill a fixed
      `acpi::Madt` (LAPIC address, `PCAT_COMPAT`, up to 256 processors, up to
      4 I/O APICs, up to 16 overrides).
    - `qos/cpuid.h`: `rdmsr` / `wrmsr` helpers, `MSR_APIC_BASE`, the APIC bits.
    - `Src/cpp/kernel/interrupts/apic.cpp`, `qos/kernel/apic.h`: map both pages, read the LAPIC
      version and the I/O APIC's input count; print the boot line.
2. **8259 out of the way** (milestone 2)
    - `Src/cpp/kernel/interrupts/pic.cpp`, `qos/kernel/pic.h`: remap to 0x20-0x2F and
      mask all.
    - IDT stubs for 0x20-0x2F: a spurious IRQ 7 / 15 is ignored, anything else
      prints the exception-style line (it should never come).
3. **First interrupt** (milestone 3)
    - IRQ stubs in `Src/include/irq.inc` (0x20-0x3F then, 0x20-0x77 now, and 0xFF), with a common
      entry that saves registers and calls `irq_handler(vector, cs)`; the
      APIC's handlers (`apic::handle_*`) send the EOI, except the spurious
      one.
    - Tested: the self-test, `int 0xFF` (counted as spurious, no EOI), an
      unused vector (`int 0x33`: the red line). An APIC error could not be
      provoked under KVM: a self-interrupt on an illegal vector (5) leaves
      the ESR at 0 there, so `handle_error` is untested.
    - Enable the LAPIC (SVR), set the error LVT; send a self-interrupt through
      the ICR, `sti`, wait for the count to change, `cli`; print the result.
4. **Timer tick** (milestone 4)
    - Calibrate: PIT channel 2 one-shot of 10 ms (ports 0x42/0x43, gate and
      output on port 0x61), count how far the LAPIC timer ran down meanwhile.
    - Periodic LAPIC timer at that count; the handler counts ticks
      (`qos::apic::ticks()`).
    - IF = 1 in the kernel right after the timer starts (not after
      `install_modules`: the handler only counts and sends the EOI, so the
      code it interrupts needn't be reentrant, and the boot's tick count would
      otherwise be about 0). Programs kept IF = 0 at first (now IF = 1, see
      below): `enter_user` saves the kernel's EFLAGS and `exit_to_kernel`
      restores them, so the kernel gets its IF back after a program.
    - Done: KVM's LAPIC timer counts 0x98B01 per 10 ms after dividing by 16
      (a 1 GHz bus clock); 500 ms of PIT time gave exactly 50 ticks, also
      after programs had run.
5. **Keyboard** (milestone 5)
    - I/O APIC entry for GSI 1 -> vector 0x41, unmasked; mask LINT0 (no more
      ExtINT).
    - Handler reads port 0x60 and turns make codes into characters (a small
      set-1 table); first just printed, then published as an event on a
      topic `keyboard` so a program can read it through its mailbox.
    - Done: printed (US layout, shift; at first without Tab and Backspace).
      Tested with `KEYS="h e l l o spc shift-q o s shift-1 ret" ./run.sh
      --headless`, also with `-smp 2`, and that `-cpu qemu64,-apic` still
      boots (no keyboard then). Keys typed before `keyboard::init` are drained
      and lost; keys typed while the kernel prints land inside its lines (the
      printing risk below). Since then: published on the topic `keyboard`, no
      longer printed.

## Testing

All with `./run.sh --headless` and temporary code taken out afterwards, as the
rest of QOS.

| Milestone | Check |
| --- | --- |
| 1 | The boot line matches the table above; with `-smp 2` it says 2 CPUs |
| 2 | Boot output unchanged; `inb(0x21)` and `inb(0xA1)` (the masks, IMR) read 0xFF |
| 3 | "APIC: self-test ok"; ESR reads 0 |
| 4 | Ticks counted over a known PIT delay are within a few percent of 100 Hz; the boot now ends in `forwarded_calls::serve_forever` |
| 5 | `qemu-system-i386 ... -monitor stdio` and `sendkey a`: the character appears (or use the QEMU window) |

Also: with `-cpu qemu64,-apic` under TCG (no APIC in CPUID), QOS must print
that there is no APIC and keep working without interrupts.

## Risks and open questions

- **Interrupts in programs** (decided, done with the keyboard events):
  programs run with IF = 1 (`USERMODE_EFLAGS` `0x202`). The CPU switches to
  the TSS kernel stack; system calls and module calls stay safe because
  their gates are interrupt gates.
- **Code that assumes no interrupts.** `bios_interrupt` (stage 2 only),
  `stacks::call_on_stack`, the frame allocator and paging edits are not
  reentrant. Handlers must not call them; for now they only count, print or
  publish an event.
- **Printing from a handler** can interleave with the kernel's own output.
  Acceptable for milestones 3-5 as a test; later, handlers publish events only.
- **ACPI tables are at about 127MB**, above the 4MB mapped: read through the
  scratch page. With a lot of RAM they may sit higher; the RSDT holds 32-bit
  addresses, so they are always below 4GB.
- **Kernel size.** QKernel's file may be 1MB, and with its `.bss` it must end
  below 2MB (120KB and 125KB below it on 2026-12-16), and `.rodata` is nearly
  a full page. ACPI, APIC, PIC and IRQ stubs should fit; the keyboard map
  could go in a module.
- **No APIC** (`-cpu qemu64,-apic`): stay with interrupts off, as now.
- **Open:** a keyboard module (`kbd`) instead of kernel code, once interrupts
  can reach modules? That needs a way for a module to own a vector: there is
  one since for MSIs (`interrupts::attach`), not for an I/O APIC input.
