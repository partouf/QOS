#!/bin/sh
# Put QOS into this machine's GRUB menu, booted through Syslinux's memdisk:
# GRUB loads memdisk (linux16) and Output/qos.img (initrd16), memdisk
# makes the image a BIOS disk in memory, and QOS reads its files from that
# memory (the module fs), never from the machine's disks (Docs/Running.md,
# "GRUB"). For BIOS GRUB (grub-pc) only: memdisk needs the BIOS.
#
#   sudo tools/grub_install.sh            copy Output/qos.img and memdisk to
#                                         /boot/qos/ and write the entry
#                                         "QOS" into /boot/grub/custom.cfg
#   sudo tools/grub_install.sh --remove   take both away again
#
# /etc/grub.d/41_custom reads custom.cfg at every boot, so no update-grub
# is needed. Other entries in custom.cfg are kept: only the lines between
# "### QOS begin" and "### QOS end" are this script's. After a rebuild,
# run it again to put the new image there. MEMDISK=path for another
# memdisk (default /usr/lib/syslinux/memdisk, package syslinux-common).
set -e

cd "$(dirname "$0")/.."
MEMDISK=${MEMDISK:-/usr/lib/syslinux/memdisk}
DIRECTORY=/boot/qos
CUSTOM=/boot/grub/custom.cfg

fail() {
	echo "error: $*" >&2
	exit 1
}

[ "$(id -u)" -eq 0 ] || fail "needs root: sudo $0 $*"
[ -f "$CUSTOM" ] || [ -d "$(dirname "$CUSTOM")" ] || fail "no $(dirname "$CUSTOM"): is GRUB installed?"

# custom.cfg without our entry (empty if there was nothing else)
without_entry() {
	if [ -f "$CUSTOM" ]; then
		sed '/^### QOS begin/,/^### QOS end/d' "$CUSTOM"
	fi
}

if [ "$1" = "--remove" ]; then
	rest=$(without_entry)
	if [ -n "$rest" ]; then
		printf '%s\n' "$rest" > "$CUSTOM"
	else
		rm -f "$CUSTOM"
	fi
	rm -f "$DIRECTORY/qos.img" "$DIRECTORY/memdisk"
	rmdir "$DIRECTORY" 2> /dev/null || true
	echo "QOS removed from the GRUB menu"
	exit 0
fi

[ ! -d /sys/firmware/efi ] || fail "this machine boots with UEFI; memdisk needs BIOS GRUB (grub-pc)"
[ -f /boot/grub/i386-pc/linux16.mod ] || fail "no BIOS GRUB (/boot/grub/i386-pc/linux16.mod)"
[ -f Output/qos.img ] || fail "no Output/qos.img: run ./compile.sh first"
[ -f "$MEMDISK" ] || fail "no $MEMDISK (apt install syslinux-common, or MEMDISK=path)"

mkdir -p "$DIRECTORY"
cp Output/qos.img "$DIRECTORY/qos.img"
cp "$MEMDISK" "$DIRECTORY/memdisk"

# The paths as GRUB sees them: within the file system /boot/qos is on
# (/qos when /boot is a partition of its own), found by its UUID
mount_point=$(findmnt -no TARGET -T "$DIRECTORY")
uuid=$(findmnt -no UUID -T "$DIRECTORY")
[ -n "$uuid" ] || fail "no UUID for the file system of $DIRECTORY"
path=${DIRECTORY#"${mount_point%/}"}

rest=$(without_entry)
{
	[ -z "$rest" ] || printf '%s\n' "$rest"
	cat << EOF
### QOS begin (tools/grub_install.sh; run it with --remove to take it out)
menuentry "QOS" {
	search --no-floppy --fs-uuid --set=root $uuid
	linux16 $path/memdisk harddisk
	initrd16 $path/qos.img
}
### QOS end
EOF
} > "$CUSTOM.new"
mv "$CUSTOM.new" "$CUSTOM"

echo "QOS is in the GRUB menu: $DIRECTORY/qos.img ($(wc -c < "$DIRECTORY/qos.img") bytes), entry in $CUSTOM"
