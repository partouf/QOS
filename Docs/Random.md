# Random numbers without RDRAND: TSC against HPET jitter (design)

Status: built (2026-12-08): QKernel's module `randomness` (not `random`,
which clashes with C's `random()` from `<stdlib.h>`), with Monocypher
(`third_party/monocypher`) for ChaCha20 and BLAKE2b; `/dev/urandom`,
`getentropy` and `netstack` use it. On the E-350 `/dev/urandom` gives
bytes seeded from the jitter alone.

## Why

`/dev/urandom` (`Docs/FsLayers.md`), libposix's `getentropy` and `netstack`'s
sequence-number secret all took their randomness, before this module, from the
processor's RDSEED and RDRAND. The E-350 (AMD Bobcat, 2011) has neither
(checked: CPUID leaf 1 ECX bit 30 clear, highest leaf 6), so there
`/dev/urandom` failed with EIO, `getentropy` with ENOSYS, and ports that need
random numbers (OpenSSL) didn't work.

## The idea

Harvest physical noise from two clocks that run from different
oscillators: the TSC (the processor's clock, 1.6 GHz on the E-350) and the
HPET (its own 14.318 MHz crystal). Counting TSC cycles across HPET ticks
gives counts whose lowest bits wander with the phase noise between the two
crystals and the crossing between their clock domains; nothing in software
decides them. Those samples are compressed by a hash into a 256-bit seed,
which keys a fast generator (ChaCha20) that gives the bytes. The generator
is reseeded from fresh samples now and then.

This is what jitter-based sources do (Linux's `jitterentropy`, Havege):
not a perfect source, but unpredictable to anyone outside the machine,
where RDRAND isn't there.

## Where it lives

`fs` (a boot module) can't import a module from the disk, so the source
must be in QKernel or in `fs`. Options:

1. **A QKernel module `random`** (like `cpus`, `uptime`): `random::fill`,
   RDSEED/RDRAND where there are, else the harvested generator. QKernel
   already has the ACPI tables and device memory, and `Perf.md` plans the
   HPET as its reference clock anyway. Every user gets the same source:
   `fs`'s devices, `netstack`, and libposix's `getentropy` (then a module
   call instead of instructions; it works on the E-350 too).
2. **Inside `fs`** (next to `cpu_random`): only `/dev/urandom` gets it;
   `getentropy` and `netstack` stay as they are, and `fs` starts and owns
   the HPET, which isn't a file system's job.

## Measured (milestone 1)

Temporary code in `mods/startup`: the HPET started, TSC cycles counted
across 64 HPET ticks, 4096 times, interrupts off.

| | E-350 | QEMU (KVM) |
|---|---|---|
| HPET | 14.318 MHz (period 69,841,278 fs), left stopped by the BIOS | 100 MHz (emulated) |
| TSC cycles per sample | mostly about 6,550 or 7,860 (64 ticks: 4.47 us, about 7,150 at 1.6 GHz); outliers 1,374..294,522 | 40,486..147,406 |
| low 8 bits | 119 distinct values, the most common 646 of 4096 times | 128 distinct (even only), the most common 48 times |
| bit 0 set | 1,626 of 4,096 | never (the TSC moves in steps of 2) |

On the E-350 the samples fall into two groups about 1,300 cycles apart:
the slow HPET read (about 0.8 us) landing before or after a tick. Within
each the counts vary by tens of cycles. The most common low byte, 646 of
4096, gives about 2.7 bits of min-entropy per sample, assuming the samples
are independent (they aren't fully). Credited: 0.5 bit per sample, so a
256-bit seed needs 512; a harvest takes 4096 (eight times that), about
18 ms. The outliers (up to about 184 us) are most likely the BIOS's
system management interrupts: the health checks must not take them for a
failure. In QEMU the noise comes mostly from the virtual machine's exits
on every HPET read: usable, but it says nothing about real hardware.

## The parts

| Part | Does |
|---|---|
| HPET access (`Src/cpp/kernel/time/hpet.cpp`) | find it (the ACPI table `HPET`), map its registers, start its main counter if stopped (the E-350's BIOS leaves it stopped), read the counter (32 bits there: it wraps every 300 s) |
| harvest (`jitter.cpp`) | 4096 samples, each the TSC cycles across 64 HPET ticks, in parts of 256 with interrupts off; the health checks (below); a check that the HPET still counts; the samples wiped after |
| conditioning (`jitter.cpp`) | BLAKE2b (Monocypher's `crypto_blake2b`) of the samples into 32 bytes |
| generator (`randomness.cpp`) | ChaCha20 (Monocypher's `crypto_chacha20_ietf`), one key under one lock, nonce 0; a request in parts of 4KB, each first replacing the key with its keystream's first 32 bytes (fast key erasure: backtracking resistance) and giving the following blocks |
| seeding (`randomness.cpp`) | at boot, then after every 1MB of output: BLAKE2b over the old key, the harvest and RDSEED/RDRAND bytes (`Src/cpp/common/cpu_random.cpp`) where the processor has them, whichever there are (a weak source can only add). Every request goes through the generator, on every machine, so QEMU runs the E-350's path. Harvesting (about 18 ms) happens outside the generator's lock, under one of its own |
| interface (`randomness_module.cpp`, `qos/modules/randomness.h`) | `randomness::fill(span<char>)`: false only if nothing could seed it (no HPET, no RDSEED/RDRAND, or the noise failing its health tests); open to programs |
| users | `fs`'s `/dev/urandom` and `/dev/random`; libposix's `getentropy` (`Src/user/compat/posix/entropy.cpp`, a file of its own so only programs that call it import the module, which QOS's C library then brings `--as-needed`); `netstack`'s sequence-number secret (the TSC if there is no seed) and free ports; libposix's free ports and the DNS query IDs of `getaddrinfo` (musl's resolver, through `getentropy`, the clock if that fails); QKernel's own `randomness::below(bound)`: the address space layout (heap, stack, thread stack slots, libraries per boot: `Kernel.md`) and each program's stack canary (`qos::arguments::Block::random`); the tokens of shared memory (`shared_pages.cpp`, `SharedMemory.md`) |

## Health checks (NIST SP 800-90B, simplified)

- **Repetition count**: the same sample value too many times in a row means
  the source is stuck (e.g. the HPET not counting): fail.
- **Adaptive proportion**: one value taking too large a share of a window
  means far less noise than assumed: fail.
- A failed source gives no bytes (EIO), never predictable ones.

How much noise a sample carries is measured, not assumed (milestone 1);
the number of samples per seed follows from it, with a large margin
(assuming at most a fraction of a bit per sample).

## Costs

- One HPET read is about 1 µs on the E-350 (uncached device memory): a harvest
  of 4096 samples takes about 18 ms, at boot and at each reseed (every 1MB),
  not per request.
- The generator: ChaCha20, about 10 cycles per byte.

## Milestones

1. **Measure** (done, see Measured): start the HPET, take samples on the E-350 and in QEMU
   (KVM: the HPET is emulated, the jitter may differ a lot), print their
   distribution: how many distinct low-bit values, the entropy per sample
   by a min-entropy estimate. Decides whether the idea holds and how many
   samples a seed needs.
2. **The source** (done): HPET access, harvest, health checks,
   conditioning.
3. **The generator** (done) and `randomness::fill`; `fs`'s `/dev/urandom`
   and `/dev/random` on it. Checked on the E-350: two reads differ, 64KB
   with every byte value 219 to 316 times.
4. **The users** (done): libposix's `getentropy`, `netstack`'s secret.
   `data/test/devtest` checks `getentropy`.

## Open questions

1. One generator under a lock (built), or one per processor if it is ever
   contended.
2. `/dev/random` gives generator output like `/dev/urandom` (built, as
   Linux since 5.6), rather than only freshly harvested bytes.
