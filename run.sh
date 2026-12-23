#!/bin/sh
# Boot Output/qos.img as an IDE hard disk (primary master, boot drive
# 0x80) in QEMU with KVM (the real CPU, so segment limits and descriptor
# checks are enforced, unlike QEMU's default emulator). QKernel loads its
# modules and the programs from that disk (the module ata, then fs).
#
# usage: ./run.sh [--build] [--memdisk] [--ahci] [--usb] [--scratch] [--serial FILE] [--headless FILE] [--gdb] [-- QEMU ARGS...]
#   --build          run compile.sh first
#   --memdisk        boot it as GRUB does (tools/grub_install.sh): Syslinux's
#                    memdisk (MEMDISK=path, default /usr/lib/syslinux/memdisk)
#                    with the image in memory, on a q35 machine (AHCI, no IDE
#                    ports); writes stay in memory
#   --ahci           the disk on a SATA (AHCI) controller instead of IDE: a
#                    q35 machine (ICH9 AHCI, no IDE ports), whose if=ide
#                    drives are AHCI ports; the module ata drives it with DMA
#   --usb            an xHCI controller (qemu-xhci) with a USB keyboard on
#                    it (the module usb drives it); USB_HUB=1 puts a hub
#                    between them. QEMU's keys (and KEYS=) go to the USB
#                    keyboard once QOS has configured it
#   --scratch        attach Output/scratch.img (1MB, made empty if missing)
#                    as IDE primary slave: a disk to test writing on
#                    (ata disk 1), so the boot disk is never written
#   --serial FILE    write what QOS sends to COM1 (the module serial) to FILE
#                    instead of serial.log in this directory (the default,
#                    emptied at every start: follow it with tail -F serial.log)
#   --headless FILE  no window: boot, wait $WAIT seconds (default 3), save
#                    a screenshot to FILE (.png if ImageMagick's convert is
#                    installed, otherwise .ppm), print the CPU registers, quit
#                    KEYS="h i shift-a ret" types those keys (QEMU sendkey
#                    names) after the wait, before the screenshot.
#                    KEYS_AFTER=PATTERN: instead of the wait, as soon as a
#                    line of the serial log matches PATTERN (grep -E; its
#                    disk log shows a program's file calls), $WAIT seconds
#                    at most; SCREEN_AFTER=PATTERN the same before the
#                    screenshot (after the keys)
#   --gdb            start paused and wait for gdb on tcp::1234
#                      gdb: set architecture i386
#                           target remote :1234
#                           symbol-file Output/corestg2.elf
#                           hbreak *0xa00
#                           continue
#   other arguments are passed to QEMU, e.g. ./run.sh -m 512
#
# The CPU is the host's (-cpu host: its features as CPUID reports them,
# RDSEED and RDRAND among them, which getentropy needs); CPU=model for
# another, e.g. CPU=qemu32 (QEMU's default: no NX, no RDSEED or RDRAND).
# -no-reboot is set: a triple fault (or a restart) stops QEMU instead of
# rebooting; REBOOT=1 leaves it out, so a restart (sudo reboot) boots again.
# QEMU gets SMP processors (default 6, Docs/SMP.md): SMP=1 ./run.sh for one.
# SMP_TOPOLOGY gives them a layout (QEMU's -smp keys), e.g.
# SMP=8 SMP_TOPOLOGY=sockets=1,cores=4,threads=2 for 4 cores with
# Hyper-Threading (bin/lscpu shows what QOS finds).
# Boot another image with IMG=path ./run.sh ...
# QOS_64=1 boots the 64-bit image (Output/qos64.img, Docs/LongMode.md) in
# qemu-system-x86_64: qemu-system-i386 hides long mode from the guest.
# FAT=path attaches a FAT16 image as IDE primary slave (ata disk 1), e.g.
# FAT=Output/fat16.img (tools/make_fat16.sh, Docs/Fat16.md); not with --scratch.
set -e

if [ "$QOS_64" = 1 ]; then
	QEMU=${QEMU:-qemu-system-x86_64}
else
	QEMU=${QEMU:-qemu-system-i386}
fi
WAIT=${WAIT:-3}
SMP=${SMP:-6}
# never more than QOS runs on (cpu::MAX_CPUS in qos/kernel/cpu.h) nor than
# the host has
QOS_MAX_CPUS=$(sed -n 's/^constexpr std::uint32_t MAX_CPUS = \([0-9]*\);.*/\1/p' Src/cpp/include/qos/kernel/cpu.h 2>/dev/null)
QOS_MAX_CPUS=${QOS_MAX_CPUS:-8}
HOST_CPUS=$(nproc 2>/dev/null || echo "$QOS_MAX_CPUS")
for limit in "$QOS_MAX_CPUS" "$HOST_CPUS"; do
	if [ "$SMP" -gt "$limit" ]; then
		echo "run.sh: SMP=$SMP is more than $limit (QOS: at most $QOS_MAX_CPUS, this host: $HOST_CPUS), using $limit" >&2
		SMP=$limit
	fi
done

build=0
scratch=0
memdisk=0
ahci=0
usb=0
serial=""
headless=""
gdb=0
while [ $# -gt 0 ]; do
	case "$1" in
	--build)    build=1; shift ;;
	--memdisk)  memdisk=1; shift ;;
	--ahci)     ahci=1; shift ;;
	--usb)      usb=1; shift ;;
	--scratch)  scratch=1; shift ;;
	--serial)   serial=$2; shift 2 ;;
	--headless) headless=$2; shift 2 ;;
	--gdb)      gdb=1; shift ;;
	--)         shift; break ;;
	*)          break ;;
	esac
done

# paths given by the caller are relative to where they ran us
[ -n "$IMG" ] && IMG=$(realpath -m "$IMG")
[ -n "$FAT" ] && FAT=$(realpath -m "$FAT")
[ -n "$headless" ] && headless=$(realpath -m "$headless")
[ -n "$serial" ] && serial=$(realpath -m "$serial")

cd "$(dirname "$0")"
if [ "$QOS_64" = 1 ]; then
	IMG=${IMG:-Output/qos64${QOS_CPU:+-$QOS_CPU}.img}
else
	IMG=${IMG:-Output/qos${QOS_CPU:+-$QOS_CPU}.img}
fi

if [ $build -eq 1 ]; then
	./compile.sh
fi

if [ ! -f "$IMG" ]; then
	echo "error: $IMG not found, run ./compile.sh (or ./run.sh --build)" >&2
	exit 1
fi

if [ ! -r /dev/kvm ] || [ ! -w /dev/kvm ]; then
	echo "error: no access to /dev/kvm (is KVM enabled, and are you in the kvm group?)" >&2
	exit 1
fi

# A terminal started from a snap app (e.g. the VS Code snap) exports paths
# into the snap. QEMU's GTK window then loads the snap's libraries and dies
# with "symbol lookup error ... /snap/core20/.../libpthread.so.0". Drop those
# variables when they point into /snap.
for var in GTK_PATH GTK_EXE_PREFIX GTK_IM_MODULE_FILE GIO_MODULE_DIR \
	GDK_PIXBUF_MODULE_FILE GDK_PIXBUF_MODULEDIR GSETTINGS_SCHEMA_DIR \
	LOCPATH LD_LIBRARY_PATH LD_PRELOAD; do
	eval "val=\${$var:-}"
	case "$val" in
	*/snap/*) unset "$var" ;;
	esac
done

if [ $memdisk -eq 1 ]; then
	set -- -machine q35 -kernel "${MEMDISK:-/usr/lib/syslinux/memdisk}" -initrd "$IMG" -append harddisk "$@"
elif [ $ahci -eq 1 ]; then
	set -- -machine q35 -drive "file=$IMG,format=raw,if=ide" -boot c "$@"
else
	set -- -drive "file=$IMG,format=raw,if=ide" -boot c "$@"
fi
if [ -n "$FAT" ]; then
	if [ $scratch -eq 1 ]; then
		echo "FAT= and --scratch both want IDE primary slave" >&2
		exit 1
	fi
	set -- -drive "file=$FAT,format=raw,if=ide,index=1" "$@"
fi
if [ $scratch -eq 1 ]; then
	if [ ! -f Output/scratch.img ]; then
		truncate -s 1M Output/scratch.img
	fi
	set -- -drive "file=Output/scratch.img,format=raw,if=ide,index=1" "$@"
fi
if [ $usb -eq 1 ]; then
	if [ -n "$USB_HUB" ]; then
		set -- -device qemu-xhci,id=xhci -device usb-hub,bus=xhci.0,port=1,id=hub -device usb-kbd,bus=xhci.0,port=1.1 "$@"
	else
		set -- -device qemu-xhci,id=xhci -device usb-kbd,bus=xhci.0 "$@"
	fi
fi
set -- -serial "file:${serial:-serial.log}" "$@"
set -- -enable-kvm -cpu "${CPU:-host}" $([ "$REBOOT" = 1 ] || echo -no-reboot) -smp "$SMP${SMP_TOPOLOGY:+,$SMP_TOPOLOGY}" "$@"

if [ $gdb -eq 1 ]; then
	set -- "$@" -S -gdb tcp::1234
	echo "waiting for gdb on tcp::1234"
fi

if [ -z "$headless" ]; then
	exec "$QEMU" "$@"
fi

# headless: drive the QEMU monitor over stdin
ppm="${headless%.*}.ppm"
log="${serial:-serial.log}"
# until_logged PATTERN: until a line of the serial log matches, $WAIT
# seconds at most (polled)
until_logged() {
	local tries=$((WAIT * 5))
	while [ $tries -gt 0 ] && ! tr -d '\r' < "$log" 2>/dev/null | grep -aqE "$1"; do
		sleep 0.2
		tries=$((tries - 1))
	done
}
: > "$log"	# so that until_logged sees only this run's lines
{
	if [ -n "$KEYS_AFTER" ]; then
		until_logged "$KEYS_AFTER"
	else
		sleep "$WAIT"
	fi
	for key in $KEYS; do		# KEYS="h i ret": typed through the monitor
		echo "sendkey $key"
		sleep 0.1
	done
	if [ -n "$SCREEN_AFTER" ]; then
		until_logged "$SCREEN_AFTER"
	fi
	[ -n "$KEYS" ] && sleep 0.5
	echo "screendump $ppm"
	echo "info registers"
	sleep 1
	echo quit
} | "$QEMU" "$@" -display none -monitor stdio 2>&1 |
	grep -E "^(EAX|ESI|EIP|ES |CS |SS |DS |GDT|IDT|CR0)" || true

if [ ! -f "$ppm" ]; then
	echo "no screenshot: QEMU stopped early (triple fault?)" >&2
	exit 1
fi
if [ "$ppm" != "$headless" ] && command -v convert >/dev/null 2>&1; then
	convert "$ppm" "$headless"
	echo "screenshot: $headless"
else
	echo "screenshot: $ppm"
fi
