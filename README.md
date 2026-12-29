# QOS

A hobby x86 operating system, 32-bit and 64-bit. It started in 2004 as
pure NASM and is now mostly freestanding C++26, with its own boot loader,
kernel, modules and programs. It boots from a disk image on QEMU and on real PCs (BIOS or the
CSM of a UEFI firmware).

## What it has

- **Boot**: a boot sector and stage 1 in NASM, stage 2 in C++ (protected
  mode, reads the kernel and the first modules through the BIOS), then
  QKernel at 1MB.
- **Kernel (QKernel)**: paging (four levels in the 64-bit image; PAE with
  NX, or classic, in the 32-bit one), the local and
  I/O APIC, a timer, the keyboard, every core started (SMP), system calls,
  an event system, ring 3 programs (ELF) and ring 0 modules (relocatable
  ELF with exports that programs and other modules call).
- **Cores**: programs run on the application processors, one per core by
  default; chosen cores can be **shared**, running several programs that
  take turns cooperatively (`Docs/Cooperative.md`). Idle cores halt, and
  the kernel counts CPU time per core and per program.
- **Storage**: IDE and SATA (AHCI) disks, MBR and GPT partitions, QOS's
  own file system, FAT16 and FAT32.
- **Network**: drivers for the Intel e1000, the Realtek RTL8139 and the
  RTL8168/8169 family (interrupts as messages, MSI, where the card has
  them); an IPv4 stack with ARP, UDP and TCP; BSD sockets for programs,
  QOS's own and Linux programs (through `bin/linux`); an SSH server; a
  network terminal (telnet).
- **Graphics and sound**: a pixel framebuffer (Bochs VBE, the AMD E-350's
  GPU) with text terminals drawn in it, a Wayland server, HD Audio.
- **USB**: keyboards (xHCI), disks read only (xHCI, EHCI).
- **Security**: signed modules and system programs, clearances of privilege,
  `sudo` with SSH keys.
- **Hardware**: PCI, ACPI tables, temperature sensors of AMD processors,
  performance counters (Intel and AMD).
- **Programs**: hosted C++ with QOS's own runtime and picolibc as the C
  library, `<filesystem>`, {fmt}, threads, and ports built from source:
  Lua, zlib, OpenSSL, curl, nginx, PCRE2 and others (`ports/`); a package
  manager (`sbin/pkg`); Linux programs through `bin/linux`.

## Building

Requirements: Linux with NASM, GCC (the scripts use 16.2), CMake, Ninja,
Meson (for picolibc) and QEMU with KVM to run it.

    ./compile.sh            # everything, into Output/qos.img (about 50 s)
    ./build.sh kernel ls    # rebuild single parts into the image
    ./ports.sh lua          # a third-party port, on request
    QOS_64=1 ./build.sh kernel modules programs   # the 64-bit image, Output/qos64.img

The host tool `qosfs` (reads and writes QOS disk images) is built once
with `cmake -S tools/qosfs -B Output/qosfs -G Ninja && cmake --build Output/qosfs`.
Host tests of the pure parts (the TCP state machine, protocols, the
temperature decoding) run with `tools/tests/run.sh`. Details:
`Docs/Build.md`.

## Running

    ./run.sh                          # QEMU with KVM, the image as an IDE disk
    ./run.sh --ahci                   # the disk on a SATA controller
    ./run.sh --headless shot.png      # no window: boot, wait, screenshot
    SMP=2 ./run.sh                    # two processors: the second is shared
    QOS_64=1 ./run.sh                 # the 64-bit image

Everything printed from stage 2 on also goes to COM1, `serial.log`. At boot
QOS starts a few programs, each on a terminal of its own (Alt+F1 .. Alt+F8):
`motd`, `ls`, the shell `sh` (the one shown), `lspci`, the Wayland server's
desktop, and `ftasklist`, a `top`-like view of the cores and programs, on the
last terminal; and its daemons, among them `sshd`, `sudod` and `nettermd`,
which serves a terminal over telnet. Details: `Docs/Running.md`.

On a real PC the image is written to a disk and booted the legacy way.
`sbin/probed` serves a Lua state over TCP, through which a running
machine can be inspected (ports, MSRs, PCI, memory, every module export)
and given a new image: `tools/probe.py HOST --flash qos.img --disk N
--model TEXT`.

## Layout

| Path | What |
|---|---|
| `Src/boot.asm`, `Src/Root/`, `Src/include/` | boot sector, stage 1, NASM shared code |
| `Src/cpp/stage2/` | stage 2 |
| `Src/cpp/kernel/` | QKernel |
| `Src/cpp/include/qos/` | headers, divided by who may use them |
| `Src/modules/` | ring 0 modules (`ata`, `fs`, `netstack`, `channels`, ...) |
| `Src/user/` | programs, the program runtime, libposix |
| `ports/` | recipes for third-party libraries and programs |
| `tools/` | build scripts, `qosfs`, host tests, `probe.py` |
| `Docs/` | documentation, one file per part |

## Documentation

Start with `Docs/Build.md` and `Docs/Running.md`; the rest of `Docs/` is one
file per part, listed with their contents in the table of `CLAUDE.md`. The
same documents with a reference of the modules' exports and the system calls:
<https://partouf.github.io/QOS/> (`tools/make_api_docs.py`).
`compile.bat` is the 2004 build and no longer works.

## License

QOS is Copyright (C) 2004-2026 Partouf, licensed under the GNU General
Public License, version 2 or (at your option) any later version
(`GPL-2.0-or-later`): see `LICENSE`. The code in `third_party/` ({fmt},
picolibc, libstdc++'s headers, sajson) and the ports that `ports.sh`
downloads keep their own licenses.
