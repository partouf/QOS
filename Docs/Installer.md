# A new installer

An installer with choices for the person installing, that fetches optional
parts from the web so that the install medium stays small. **Built
(2026-12-30): the network with typed addresses and its diagnostic, the disk, file
systems and mounts, the first user and the sudo key** ("What is built"). **Not
built: DHCP, the profiles, anything from the web.** The rest of this document has the options with
their costs, and steps that can be built one at a time. The choices are the
user's ("Open choices", at the end).

How sure something is: what is said about today was read in the source or
measured, with the place where that helps. **Assumed** marks what was not
checked.

Chosen by the user (2026-12-30): the install image is small, and optional
things come from the web. The installer needs a network; there is no
offline version. It asks for:

- **File systems:** which to make, where, and where each is mounted; it
  writes `etc/mounts.conf` from that. FAT32 and ext4 both.
- **The first user**, apart from the sudo key's passphrase.
- **The network**, with a small diagnostic of the network cards for when one
  gets no address.
- **A profile**, two or so, that decides the extra packages. Everything
  else is for the person to install after starting and logging in.

QOS's own volume will grow a little now and then, so it gets room for that;
everything else is on ext4 or FAT32.

For that QOS got the replay of an ext4 journal and an `mkfs` for ext4 first
(built 2026-12-30: `Docs/Ext4.md`).

What holds for every option: 64-bit only; programs run on the application
processors only (so the installer needs a machine with at least two
processors); no preemption; no root login, `sudo` for rights; no arbitrary
limits.

And, the same day:

- **Screens:** plain questions, line by line. They work on every console,
  and can be replaced later.
- **Room for QOS's volume:** the first partition after it starts at 128 MB. It
  costs 96 MB of disk, and the volume can grow without moving anything.
- **Network:** typed addresses first, DHCP after that.

## What is built

    QOS_64=1 ./build.sh installer
    ISO=install.iso INSTALL=ask tools/make_survey_disk.sh

The CD starts `sbin/setup` on terminal 1, which runs `sbin/installer --ask`; no
logins are started, as the installer makes the first user. It asks for:

1. the network: which port (with its driver, MAC address and link), the address
   (`192.168.1.20/24`), gateway and nameserver. They are used at once
   (`netstack::read_settings`), and `bin/netdiag` says whether the network works. If
   not, it asks again with the last answers as proposals; it goes no
   further without a network;
2. the disk, with what is on each now;
3. for every partition of the other disks, whether to mount it and where (it is
   tried read-only at once); those disks stay as they are;
4. the partitions: one ext4 for the rest of the disk at `/data`, or one to three
   of one's own, each with a size, ext4 or FAT32, and a name to mount it at or
   none. One, perhaps on another disk, has to be `/data`: homes and packages
   are there;
5. the first user's name (at most 8 characters, so that `/users/NAME.key`
   fits) and password.

Then it shows what will be there and what is lost. **No disk is
written before `erase` is typed**; anything else starts over. Then, with the CD's QOS
as the volume to be installed (order A below): the table without boot code, `sbin/mkfs`
for each partition, mounted, `etc/mounts.conf`, the certificate authorities for
HTTPS (`data/etc/ssl/cert.pem`, with a link at `/etc/ssl`), the user with the home, `sbin/sudokey`
(the passphrase is shown there and `yes` asked), the drivers whose device isn't in
the machine removed (`Docs/HardwareSupport.md`; it says which), all unmounted, the
volume copied and compared, and sector 0 with the boot code last. So a disk on
which something failed doesn't boot, but its old contents are gone.

| File in `Src/user/installer/` | Contents |
|---|---|
| `questions` | what is asked about the disks and the user; writes nothing |
| `network`, `network_text` | the network's questions, `etc/network.conf` and `etc/resolv.conf` in the volume in memory (the text: host test) |
| `asked` | carrying the answers out |
| `layout`, `mbr_sector` | sizes, partitions, names; sector 0 (host test: `tools/tests/run.sh installer`) |
| `boot_volume` | the volume in memory onto the disk |
| `unneeded_modules` | the drivers without a device, left out |
| `installer` | the way without questions (`INSTALL=1`, `erase`): QOS alone on the disk |

Checked in QEMU (AHCI): a disk with a GPT and two partitions replaced by
ext4 and FAT32, with an ext4 volume on a second disk kept (that disk
unchanged); an empty disk with every proposal taken; refusing at the end leaves the
disk as it was. Both boot, mount everything and let the user log in; `sudo`
takes the passphrase; `e2fsck -fn` and `fsck.fat -n` find nothing. Not tried on
a real machine, nor with power lost halfway.

The network, checked in QEMU with an e1000 and an RTL8139: an address of
another network, then the right one; the cable out, then in; no card (it says so and
ends). The installed QOS starts with those settings.

The certificate authorities are the build machine's list, or `CA_BUNDLE=path`, taken
along on the CD; nothing renews them yet. Checked: `curl https://example.com` on the
installed QOS, and a self-signed server refused.

### netdiag

`bin/netdiag [NAME]`, on the installed QOS too, goes from the card outwards and stops
at the first thing that has to be mended, saying what it is: network cards on PCI and
whether QOS has a driver, the link of each port, an address on a port with a
link and a gateway, the gateway (ARP and ping: `netstack::ping`), a name looked up
(NAME, else example.com), and with NAME a connection to its port 443. When the gateway
is silent, the counted frames (`netstack::frames`) tell a card that sends nothing
from a network where nothing is heard and one where only others are. It
can't say which of several cards lacks a driver, nor a link's speed.

Missing in the installer: keeping partitions of the disk QOS is installed on, reinstalling
with the data kept, an SSH key, the hostname, going back one question.

## Installing without questions

Next to the CD that asks, there are three ways onto a disk:

| Way | How | For |
|---|---|---|
| The install CD | `ISO=path INSTALL=1 tools/make_survey_disk.sh`, boot it | a machine without QOS |
| A disk image | `tools/make_data_disk.sh` or `make_survey_disk.sh` without `ISO`, written with `dd` from another system | a machine with another system or a rescue system |
| Updating | `sbin/pkg` with `sbin/update` (signed parts), or `tools/flash_parts.sh` and `probe.py --flash` (development images) | a machine that has QOS |

`tools/grub_install.sh` is no installation: GRUB loads the image into memory
and what is written is lost at the restart.

### The install CD, step by step

1. On the build machine: build, then `make_survey_disk.sh` copies the image,
   puts in `sbin/survey` (a shell script), `sbin/installer` and `sbin/dmesg`,
   and perhaps `NETWORK_CONF`, `SSH_USER` and `SSH_KEYS`. For a release image it
   signs with the release key.
2. GRUB on the CD loads Syslinux's memdisk with the QOS volume: a BIOS disk
   in memory. `fs` serves the root from it. The machine's own disks are only
   read until a program calls `ata::allow_writes`.
3. `mods/startup` starts the logins and daemons as always, then `sbin/survey`
   with its file's clearance, 1 on this CD.
4. The survey prints what the machine has, then runs `sbin/sudokey`: the
   sudo key's passphrase is shown once, on terminal 1.
5. `sbin/installer [--erase] [--disk N]` takes the only disk, or disk N. A
   disk with partitions is refused without `--erase`.
6. It removes `sbin/survey` and `sbin/installer` from the volume in memory,
   writes that volume to the disk's sectors 1 and up, flushes, reads it back and
   compares, and writes sector 0 last.
7. The person restarts the machine and takes the CD out. At the first
   login QOS asks for a name and password (`Docs/Sudo.md`).

What goes into the volume in memory before step 6 is therefore installed too:
the sudo key, `sshd`'s host key (made by `sudod` when there is none), users.

### What is awkward

- **Every choice is made on the build machine**, by building another CD. The
  person at the machine is asked nothing, not even whether to go on.
- **No data partition.** So no `/data`: no homes (`/data/home`,
  `homes.h:9`), no packages (`pkg` keeps everything under `data/`). It takes
  `fdisk`, `mkfs` and `mount --save` by hand afterwards.
- **The installer would erase a data partition made before it.** It writes a
  table with only entry 1.
- **Fixed addresses only.** There is no DHCP client in QOS.
- **The network settings are for QEMU** on the normal image (`e1000 0
  10.0.2.15/24`).
- **Terminal 1 is used twice:** `sudokey` shows the passphrase there, where
  `bin/login` has been running since 2026-12-30 (`startup_module.cpp:32`).
  **Assumed:** the two get in each other's way; not tried.
- **No typing over a serial console:** COM1 is output only (`serial.h`).
- **The first user is whoever comes first** to the console after the
  installation.

## Sizes

Measured on `Output/qos64.img` of 2026-12-30 18:17 and the parts in
`Output/x86_64`. `mods/bce` (32,024 bytes) and `lib/bce.fw` (111,492) are in
the default image and in `qos-system` from now on; that image was from before,
so they are added here.

| What | Bytes | gzip -9 |
|---|---|---|
| The image, 104 files | 17,277,440 | 6,869,634 |
| - of which `lib/` (5 files) | 6,048,784 | |
| - `sbin/` (26) | 4,163,560 | |
| - `bin/` (25) | 2,842,504 | |
| - `mods/` (25) | 1,214,472 | |
| - free (1 MB of it kept free on purpose) | 2,803,200 | |
| `bce` and its firmware, added | 143,516 | 72,409 |
| The install CD of 2026-12-22 | 19,607,552 | |
| - of which GRUB and the CD's own structures | 5,264,216 | |

A CD made of today's image would be about 22.7 MB (computed).

### The least an install medium needs

To boot, find a disk and a network, fetch signed packages, and install:

| Part | Files | As built | Stripped | gzip -9 | Stripped, gzip -9 |
|---|---|---|---|---|---|
| QCore, QCore2, QKernel | 3 | 164,233 | 164,233 | 82,963 | 82,963 |
| `serial pci ata fs channels userenv usb startup` | 8 | 768,120 | 518,272 | 284,647 | 230,052 |
| `netdev netstack netsockets e1000 r8169 rtl8139` | 6 | 213,296 | 155,456 | 67,254 | 52,762 |
| `bce` and `lib/bce.fw` | 2 | 143,516 | 137,276 | 72,409 | 70,252 |
| Shell, login, disk, account and sudo programs, `update`, `ntpdate` | 26 | 2,225,184 | 1,585,488 | 944,591 | 728,031 |
| `pkg` with `libcrypto`, `libssl`, `libcurl`, `libz` | 5 | 7,342,616 | 6,011,776 | 2,948,480 | 2,553,306 |
| `sshd` | 1 | 454,504 | 352,424 | 201,304 | 171,371 |
| `installer` as it is now | 1 | 59,168 | 42,272 | 23,062 | 17,941 |
| CA certificates (the build machine's) | 1 | 169,865 | 169,865 | 99,100 | 99,100 |
| **Together** | 53 | **11,540,502** | **9,137,062** | **4,723,810** | **4,005,778** |

What could come from the web instead:

| Part | As built | gzip -9 |
|---|---|---|
| `linux smb ftasklist curl hashsum wayland g19d nettermd probed lsacpi smartctl lscpu` | 2,488,048 | 1,051,867 |
| `testmod netterm thermal probe perf g19 radeon bochsvga display hdaudio hotkeys` | 233,056 | 54,516 |

What this shows:

- **Leaving out optional parts saves little:** about 2.7 MB as built, 1.1 MB
  compressed.
- **Fetching from the web is the biggest part of the medium.** `pkg` and its
  libraries are 7.3 of 11.5 MB, `libcrypto.so` alone 4.5 MB. `libcrypto` is needed
  by `sshd`, `sudo`, `sudod` and `sudokey` too, so it stays without `pkg` as well.
- **Compressing saves most.** The build machine's memdisk has code to unpack a
  gzip image, so the whole image of today would make a CD of about 12.2 MB, and
  the smallest set about 9.3 to 10 MB. **Assumed:** that it works with QOS's image
  isn't tried. The image unpacked may still be 32 MB at most.
- **GRUB is then the biggest part**, 5.3 MB. A smaller selection of its files,
  or ISOLINUX, would be smaller; how much wasn't measured.

The big optional parts were never on the image: Linux's runtime (3.2 MB in
two packages), Node (55 MB), Ubuntu's packages, compilers.

## What comes from the web

### Already packages

On the test account (`Docs/Packages.md`): `qos-system` (QKernel, the modules),
`qos-sbin`, `qos-bin`, `pkg`, `curl`, `linux`, `linux-runtime`,
`linux-gcc-runtime`, `nodejs`, `lua`, `make`, `pcre2grep`, `bsdtar`, `xz-utils`,
`signinfo`, `temperature`; and Ubuntu's own packages with `ubuntu:NAME`.

### Missing

- **An account for a release.** Everything is on a test account, with product
  names `qos-test2-...`, signed with the development key. A release image
  refuses those signatures.
- **A CA bundle**: not on the image, and no package `ca-certificates`.
  Without one no HTTPS, so it can't itself be fetched: the first one must be on
  the medium.
- **Packages for `libcrypto`, `libssl` and `libz`.** They come only with the
  image (`curl`'s package has `libcurl`), so they can't be upgraded.
- **Finer packages.** `qos-bin`, `qos-sbin` and `qos-system` are all or nothing.
  Choosing a module or program to leave out needs packages of their own (as
  `temperature` got): for instance for sound, graphics and `wayland`, the G19.
- **Profiles**: a package that only needs others, or a list the installer has.
- **QKernel while QOS runs from memory.** `fs::replace_kernel` refuses there
  (`disk.cpp:225`), and `pkg` then installs nothing of `qos-system`. So the CD
  can't bring its own QKernel up to date before it installs; the installed
  system can, after its first start.

A network driver can't come from the web to a machine that has no other
network. All four are on the medium, `bce` with its firmware included.

### How a download is checked

This exists. The manifest is signed; `pkg` checks it against
`etc/trusted_keys`, a file only clearance 0 can change. The manifest has the
SHA-256 of the archive and of every file. For the QOS volume, `sbin/update` checks
the signed manifest and the file again; QKernel and modules must have a signature
of their own too. TLS protects the way there and the key to the service, but
trust doesn't rest on it.

So the medium itself is the root of trust: whoever makes the ISO chooses the
trusted keys. Nothing lets a person check a downloaded ISO yet; a checksum and
a signature next to it would be needed. Also still so: old signed versions stay
valid (`Docs/Signing.md`).

TLS needs the right date. QOS takes it from the machine's clock; `ntpdate`
sets it, with clearance 0 to 2. A machine whose clock is wrong by years fails with
a certificate error, which the installer would have to recognise.

## The choices for the person installing

### Disk and partitions

What the boot allows today: QOS boots from sector 0 only, and its volume
is in sectors 1 to 65535. Sector 1 is where a GPT has its header. So the disk
QOS boots from has an MBR, and its first 32 MB are QOS's.

| Choice | Possible | What it costs |
|---|---|---|
| Whole disk: QOS and a data partition | with the parts there are: `fdisk`, `mkfs`, `mount --save` | the installer must keep both entries of the table, and give the disk a signature (a blank disk has 0; `mounts.conf` finds the partition by it) |
| Whole disk, QOS only | today's | no homes, no packages |
| QOS again, the data partition kept | needs building; the layout is recognisable (entry 1 of type `0x7F`, 1 to 65535) | users, keys, `mounts.conf`, `links.conf` and `libpaths` are on the QOS volume: they must be carried over, or are lost |
| Data on another disk | as the first; MBR or GPT there | the installer asks for two disks |
| Next to another system on the same disk | only if the first 32 MB are free, which is rare (partitions usually start at 1 MB), and its boot code in sector 0 is replaced | booting from a partition has to be built first (`Docs/PartitionedDisk.md`, a draft with open questions) |

An MBR and `fs`'s 32-bit sector numbers reach 2 TB. Disks are IDE or AHCI;
`usb` only reads. QOS has no driver for NVMe, virtio or a RAID controller, so
the installer has to say "no disk QOS can use" and list what `pci` found.

### Room for QOS's own volume

Its format reaches 65,535 sectors (32 MB); the image has 17.4 MB in it. The
installer gives it all 32 MB at once, so 14.6 MB is free to grow into: today's
CD does that too. Growing past that takes a change of the format (16-bit sector numbers, defined
three times, and stage 1 and 2 read it). The partitions after it can't be moved
later, so the first of them starts further on, and the room between stays
unused until then: at 128 MB it costs 96 MB of the disk, at 256 MB 224 MB. How much is a
choice.

### File systems and mounts

A list the person changes until it is right; QOS's own volume is fixed in it.
For example:

| Partition | Size | File system | Mounted at |
|---|---|---|---|
| 1 | 32 MB | QOS | (the root) |
| 2 | 200 GB | ext4 | `/data` |
| 3 | the rest | FAT32 | `/shared`, or not at all |

- For each: a new partition with its size, or one that is there; made anew
  (FAT32, ext4) or kept as it is; the name it is mounted under, perhaps
  read-only, or not mounted. Partitions of other disks too.
- It starts with a proposal: one data partition over the rest of the disk, at
  `/data`.
- Checked before anything is written: names once each and possible in
  `mounts.conf`; something at `/data`, since `pkg` and the homes are there; sizes.
- The lines in `mounts.conf` name a partition by the disk's signature and its
  number (MBR) or by its GUID (GPT), as `mount --save` writes them. A blank
  disk gets a signature first.
- An MBR has four entries, QOS's among them; logical partitions can't be made.

| | FAT32 | ext4 |
|---|---|---|
| Made on QOS | `sbin/mkfs` | `sbin/mkfs -t ext4` |
| Owners and modes of homes | none: every user may read and change them | kept and enforced |
| After a cut | repaired elsewhere (`fsck.fat`) | the journal is replayed at the mount |
| Read by other systems | all | Linux |
| Ubuntu's packages | not tested | tested |

### The first user

Asked: a name, a password (twice), perhaps an SSH key. The installer makes the
user (`etc/passwd`, the default group, the password's hash), and the home on
what is mounted at `/data`, owned by the user where the file system has owners.
That is apart from the sudo key: its passphrase is made or asked for in a
step of its own, and both are said to be different things.

### Profiles

A profile is a list of packages, fetched from the web while installing.
Two for a start; what is in them is a choice:

| Profile | For instance |
|---|---|
| Server | nothing graphical: `curl`, `linux` with its runtimes; `sshd` on |
| Workstation | as well: `make`, `lua`, what the terminals and graphics need |

### Network

| Choice | Today | What it costs |
|---|---|---|
| Fixed address, gateway, nameserver | built: `netstack` reads its settings again (`read_settings`) | |
| DHCP | not there | a client (a program, or in `netstack`), renewing a lease, sending without an address yet; the same change in `netstack` |

With several ports the person has to see which has a link: `ifconfig` shows
it, with the MAC address.

**The diagnostic**, a small program (on the installed system too), offered when
the network fails and at any time before. It goes from the card outwards and says
at which step it stops, in words:

1. Network controllers on PCI, each with its driver, or "no driver in QOS" with
   its vendor and device number.
2. Per port: whether the driver started, MAC address, link and speed ("no
   cable, or the other end is off"), interrupts or polled.
3. Frames sent and received, counted while it runs: "sends, but nothing comes
   back" is a different fault from "hears others, but gets no answer".
4. The address: DHCP asked, offered, refused or silent, or the one typed.
5. The gateway answers ARP and ping; a nameserver answers; the package server
   can be reached over HTTPS (with the clock's date, when a certificate is refused).

Built as `bin/netdiag`, but for DHCP, HTTPS, and the link's speed and errors,
which every driver would have to tell (`NetworkDevice` has neither).

### The rest

| Choice | Where it goes | Remarks |
|---|---|---|
| SSH key | `/users/NAME.pub` | names of at most 8 characters there; typing a key isn't practical: from a USB stick (`/usb`), a URL, or the answer file |
| Sudo key | `sbin/sudokey`: a new one, passphrase shown once; or a public key of the person's own in `etc/sudo_allow` | the second never shows a secret, so it suits unattended installing |
| Hostname | `etc/hostname` | |
| Keyboard | only the US layout exists (`keyboard.cpp:88`) | other layouts are work in QKernel; until then the installer can only say so, and it matters for passwords |
| Time | the machine's clock, or `ntpdate` | |
| Services | `sshd` on or off | `mods/startup` starts a fixed list today: a choice means a setting it reads |

### Without a person: an answer file

For a rented server with only a remote console. A text file in the form of
QOS's other settings (`qos/config_reader.h` reads it), a choice per line. For
example, the names invented here:

```
disk        model "WDC WDS100T2B0A"     # or: only, or serial ...; not a number that depends on the port
erase       yes                         # without this line a disk with partitions is left alone
partition   2 200G ext4 mount data
partition   3 rest fat32 mount shared
network     bce 0 203.0.113.10/24 gateway 203.0.113.1
nameserver  208.67.222.222
hostname    box
user        anna
ssh-key     anna ssh-ed25519 AAAA...
sudo-key    3 ssh-ed25519 AAAA...
profile     server
when-done   restart
```

Only public keys are in it, so it holds no secrets. A password would: then as
a hash as in `etc/passwd`, or left out (logging in with the SSH key only).

How it gets to the installer:

| Way | For | Against |
|---|---|---|
| In the volume on the medium, put there by a script | no network needed; how the CD works now | an ISO per server; needs `qosfs` or a tool that makes an ISO of an ISO |
| A file on a USB stick | one ISO for all | not on a remote console with one virtual drive |
| A URL typed at the start | one ISO for all | network first; plain HTTP can be changed on the way; typing over a slow console |
| Fields at a fixed place in the ISO, filled in by a small tool | one ISO, no build tree | a format of its own; the volume is compressed or signed around it |

QOS can't read a CD's file system, so a loose file on the ISO isn't reachable.

If anything in the file is wrong or missing, the installer can stop, or ask.
Stopping is the only thing that works without a keyboard. The machine then waits
with its message on the screen and COM1.

## The flow

1. **Look:** disks, network ports, memory, clock. Nothing is written.
2. **Ask** (or read the answers): the choices above, going back is possible.
3. **Check:** link, address, name, clock, the package list; the sizes
   against the room. Problems show here, before anything is written.
4. **Confirm, once:** the disk's model, size, its partitions with their
   file systems and labels, and what will be gone. On a disk with partitions, by
   typing something (its number, "erase"), not only Enter.
5. **Write.**
6. **Fetch** the optional packages.
7. **Done:** what was installed, what failed, where the sudo passphrase is;
   restart.

Whether 5 or 6 comes first is a choice:

| Order | For | Against |
|---|---|---|
| **A.** Partition, mount the data partition on the CD's QOS, `pkg install` there, then copy the volume from memory with sector 0 last | one restart; `pkg` needs no "other root", since its files go to `/data` and its system files into the volume in memory; the disk boots only when all is there | the volume in memory has about 2.7 MB free for system files, unless it is made bigger; a break in the network delays the whole installation |
| **B.** Write the base, restart, packages at the first start | the smallest installer; the newest QKernel can come in the same way | a list of what is still to do, and something at the start that does it (with clearance 3); the person has to wait or look again |
| **C.** Write the base, then `pkg` onto it from the CD before the restart | no waiting with a disk that doesn't boot | `pkg` can't write a QOS volume on another disk: needs `fs` to mount one, or a root option in `pkg` and `update` |

In A, `pkg` compares what packages need with the QOS that runs from the CD,
which is what gets installed, so the answer is right.

### Screens

| Way | For | Against |
|---|---|---|
| Questions line by line, a default in brackets | works on every console; the same text on COM1; little to build | going back is clumsy; no overview |
| Full screen on the terminal, drawn by the installer itself with escape sequences | overview, going back; the terminals of `channels` can do it | an own small set of widgets, thrown away once `ui` is there |
| Full screen with FTXUI (there is a port) or ncurses (not ported) | widgets ready | bigger medium; needs `libstdc++` parts; not measured |
| The module `ui` (`Docs/Ui.md`) | what QOS plans for its own programs | nothing of it is built: the installer waits for it |

COM1 is output only, so whichever it is, a serial console can only watch. The
installer needs a keyboard, a remote console's virtual keyboard, or an answer
file.

If the questions give an answer file, and the installing part reads only that,
the screens can be replaced later and unattended installing is tested along
with them.

### Rights

Raw disk access is for clearance 0 and 1, and only while QOS runs from memory
(`raw_access.cpp:21`). Today the whole script runs with clearance 1. The questions
and the network can run with a higher number, and only a small part, with a
finished answer file, with clearance 1.

### What goes wrong

| What | What is then on the disk | Going on |
|---|---|---|
| No network, no link, no address | nothing written (step 3) | set it again; the installer goes no further without one |
| Certificate refused | nothing written | show the date; offer to set it |
| A download breaks off | nothing half on the disk: archives go to `/tmp` in memory and are checked before they are unpacked | `pkg` starts that archive from its beginning (it asks for no ranges); packages that were done are recorded and skipped |
| A package refused (signature, room, a need) | the others | name it at the end; installing goes on without it |
| Power lost while the volume is written | order A: the old sector 0, so the disk boots as before or not at all; of an old system there, as much as QOS's volume has written over (17 MB today) is gone | start again; everything is written anew |
| Power lost between partitioning and copying (A) | a table and an empty or partly filled data partition | the installer recognises its own layout and offers to go on or start again |
| Power lost while `pkg` places files | files without a record (`Docs/Packages.md`, "What is missing") | install the package again; **assumed** that this mends it |
| Power lost while `mkfs` works | no boot sector or ext4 superblock (written last), so no volume | format again |
| The disk reads back differently | the volume, but not sector 0's boot code: it doesn't boot | start again, or another disk |

Resuming can be left to "do it all again" (nothing to keep, the base takes
seconds to a minute or two) or use a small record of steps on the data
partition (saves big downloads such as Node's 55 MB).

An archive is held in memory whole while it is installed. The CD has the
volume in memory too, so the installer has to check the room for the largest
package.

## The media

| Medium | Today | What it takes |
|---|---|---|
| CD, or a server's virtual CD | works (QEMU; a PowerEdge R210 II over an iDRAC, 2026-12-22) | BIOS boot |
| USB stick | the ISO is made with a boot sector, so `dd` onto a stick should start GRUB and then memdisk. **Assumed**, never tried | BIOS boot from USB; the E-350's BIOS starts sticks only through UEFI, so not there. QOS itself needs only the memory then |
| Network boot (PXE) | not there. **Assumed:** PXELINUX or iPXE can load memdisk with the image as GRUB does | a DHCP and TFTP or HTTP server; no code in QOS; untested |
| Rented server with a rescue system | `dd` of a disk image, from Linux | a script for Linux that makes the image from an answer file (`qosfs`, `mkfs`); no installer on QOS needed; ext4 possible, as Linux formats it |
| Rented server without BIOS boot | not possible | a UEFI loader |

**BIOS only.** Boot sector, stage 1 and stage 2 use the BIOS, memdisk does too,
and the ISO has only a BIOS boot image. A UEFI machine needs CSM. A UEFI loader is a
project of its own (loading QKernel and the first modules, the memory map, a
picture instead of VGA text, a FAT partition to start from, a GPT, so QOS's volume
away from sector 0). It shares the last point with booting from a partition.

## Steps

Each is useful by itself. Tests are in QEMU with a blank disk on AHCI, at least
2 processors, `SCREEN_AFTER` and `KEYS_AFTER`, and are split to stay within 30
seconds. The later steps need the choices below.

1. **The CD as it is, mended** (built)**:** the passphrase's terminal, the survey's
   `temperature`, comparing before sector 0 is written.
   *Test:* install, boot the disk, use `sudo` with the passphrase.
   *Risk:* small.
2. **A smaller medium:** the volume as gzip for memdisk, stripped programs
   (`STRIP_PARTS=1`), fewer GRUB files.
   *Test:* the CD boots and installs; the installed volume passes `qosfs
   check`; sizes before and after.
   *Risk:* a BIOS on which memdisk can't unpack; crash reports without symbols.
3. **ext4 on QOS alone:** built: the journal replayed, `mkfs -t ext4`.
   *Test:* volumes made by it pass `e2fsck -fn` and are used by Linux's tools; cuts
   while writing.
   *Risk:* a wrong volume loses people's homes: test with many sizes.
4. **File systems and mounts** (built)**:** the installer makes the table, the signature, the
   file systems and `etc/mounts.conf`, and the first user with a home.
   *Test:* the disk boots with everything mounted and the user logs in; `sfdisk`,
   `fsck.fat -n` and `e2fsck -fn` on the host; a disk with partitions unchanged
   (checksum) without the confirmation.
   *Risk:* erasing the wrong disk: test with two disks.
5. **The answer file:** user, SSH key, sudo key, hostname, fixed address, disk
   by model or serial number.
   *Test:* a host test of reading it; an installation without a key pressed, then
   `ssh` into it; a file with an error changes nothing on the disk.
   *Risk:* the format stays, as people keep such files.
6. **Questions** (built, without an answer file)**:** the screens, giving an answer file for step 5.
   *Test:* typed with `KEYS_AFTER`; stopping at every question leaves the disk
   unchanged.
   *Risk:* keyboards that don't work on a console; the US layout and passwords.
7. **The network on the CD** (built, but for DHCP)**:** settings taken in while QOS runs; DHCP.
   *Test:* QEMU's user network has a DHCP server; no link and no answer too; host
   tests for the messages, as `netstack`'s others.
   *Risk:* a change in `netstack` for every machine, not only the installer.
8. **The web's basis** (built: `etc/bindist.conf` from `Src/bindist.conf`, with its read-only
   key, which is public by the user's choice, and the CA bundle)**:** a release account,
   `ca-certificates` and OpenSSL as packages.
   *Test:* `pkg update` over HTTPS on a fresh installation; a wrong clock; the mock
   (`tools/bindist_mock.py`) for the rest.
   *Risk:* a public key in every image; certificates that grow old on the medium.
9. **Packages while installing:** the profiles, order A, B or C, failures and going
   on.
   *Test:* with the mock: broken off halfway, a changed archive, no room; QEMU
   stopped in the middle, then again.
   *Risk:* a service that is slow or away; an old medium against new packages.
10. **Splitting the base:** what the medium doesn't need becomes packages.
   *Test:* the smallest medium installs everything and gets the same files as
   today's image.
   *Risk:* more packages to keep in step.
   It saves about 1.1 MB compressed (above).
11. **Other media:** the USB stick and network boot tried and described; an ISO
    for others with a checksum and a signature.
    *Test:* the ISO as a USB disk in QEMU; QEMU's TFTP server; then real machines.
    *Risk:* BIOSes differ.
12. **Later, apart:** booting from a partition (next to other systems), a UEFI
    loader, keyboard layouts.

Steps 7 to 9 build on each other; 2, 10 and 11 can be done at any time.

## Open choices

1. **When packages are installed:** A before the restart, B at the first start, C
   onto the disk.
2. **Room behind QOS's volume:** chosen, up to 128 MB.
3. **The profiles:** two, or more, and which packages are in each.
4. **The disk:** only a whole disk for now, or booting from a partition first, so
   that QOS can be next to another system? And reinstalling with the data and the
   settings kept: in the first version or later?
5. **DHCP:** a program or part of `netstack`? (Chosen: after typed addresses.)
6. **Screens:** chosen, lines.
7. **The password:** required, or may a user with only an SSH key have none?
8. **The sudo key:** a new one with its passphrase shown, a public key of one's
   own, or both offered.
9. **The answer file's way in:** on the medium, USB, a URL, fields in the ISO;
    and may it hold a password's hash?
10. **Services after installing:** `sshd` always on as now, or a choice; what about
    `nettermd` (a terminal without a login), which the image has?
11. **The account for releases:** who has it, which packages are in it, and the
    CA bundle: where it is kept and how it is renewed.
12. **Survey:** stay part of the install CD, become a choice in it, or a CD of its
    own?
13. **UEFI:** wanted for this installer at all, or BIOS only?
