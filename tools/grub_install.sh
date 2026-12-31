#!/bin/sh
# Put QOS into this machine's GRUB menu, booted through Syslinux's memdisk:
# GRUB loads memdisk (linux16) and Output/qos64.img (initrd16), memdisk
# makes the image a BIOS disk in memory, and QOS reads its files from that
# memory (the module fs), never from the machine's disks (Docs/Running.md,
# "GRUB"). For BIOS GRUB (grub-pc) only: memdisk needs the BIOS.
#
#   sudo tools/grub_install.sh [IMAGE]    copy IMAGE (Output/qos64.img) and memdisk to
#                                         /boot/qos/, write the script
#                                         /etc/grub.d/39_qos (the entry
#                                         "QOS") and run update-grub
#   sudo tools/grub_install.sh --remove   take them away again
#
# The entry is an ordinary /etc/grub.d script, so tools like Grub
# Customizer list it. After a rebuild, run it again to put the new image
# there. MEMDISK=path for another memdisk (default
# /usr/lib/syslinux/memdisk, package syslinux-common).
set -e

cd "$(dirname "$0")/.."
MEMDISK=${MEMDISK:-/usr/lib/syslinux/memdisk}
IMAGE=Output/qos64.img
DIRECTORY=/boot/qos
SCRIPT=/etc/grub.d/39_qos
CUSTOM=/boot/grub/custom.cfg	# where an earlier version of this script put the entry

fail() {
	echo "error: $*" >&2
	exit 1
}

[ "$(id -u)" -eq 0 ] || fail "needs root: sudo $0 $*"
command -v update-grub > /dev/null || fail "no update-grub: is GRUB installed?"

# The entry an earlier version wrote into custom.cfg, taken out
remove_old_entry() {
	if [ -f "$CUSTOM" ] && grep -q '^### QOS begin' "$CUSTOM"; then
		rest=$(sed '/^### QOS begin/,/^### QOS end/d' "$CUSTOM")
		if [ -n "$rest" ]; then
			printf '%s\n' "$rest" > "$CUSTOM"
		else
			rm -f "$CUSTOM"
		fi
	fi
}

if [ "$1" = "--remove" ]; then
	remove_old_entry
	rm -f "$SCRIPT" "$DIRECTORY/qos.img" "$DIRECTORY/memdisk"
	rmdir "$DIRECTORY" 2> /dev/null || true
	update-grub
	echo "QOS removed from the GRUB menu"
	exit 0
fi

[ -z "$1" ] || IMAGE=$1
[ ! -d /sys/firmware/efi ] || fail "this machine boots with UEFI; memdisk needs BIOS GRUB (grub-pc)"
[ -f /boot/grub/i386-pc/linux16.mod ] || fail "no BIOS GRUB (/boot/grub/i386-pc/linux16.mod)"
[ -f "$IMAGE" ] || fail "no $IMAGE"
[ -f "$MEMDISK" ] || fail "no $MEMDISK (apt install syslinux-common, or MEMDISK=path)"

mkdir -p "$DIRECTORY"
cp "$IMAGE" "$DIRECTORY/qos.img"
cp "$MEMDISK" "$DIRECTORY/memdisk"

# The paths as GRUB sees them: within the file system /boot/qos is on
# (/qos when /boot is a partition of its own), found by its UUID
mount_point=$(findmnt -no TARGET -T "$DIRECTORY")
uuid=$(findmnt -no UUID -T "$DIRECTORY")
[ -n "$uuid" ] || fail "no UUID for the file system of $DIRECTORY"
path=${DIRECTORY#"${mount_point%/}"}

cat > "$SCRIPT" << EOF
#!/bin/sh
# QOS, booted through memdisk (written by tools/grub_install.sh in the QOS
# repository; sudo tools/grub_install.sh --remove takes it out)
cat << 'ENTRY'
menuentry "QOS" {
	search --no-floppy --fs-uuid --set=root $uuid
	linux16 $path/memdisk harddisk
	initrd16 $path/qos.img
}
ENTRY
EOF
chmod 755 "$SCRIPT"
remove_old_entry
update-grub

echo "QOS is in the GRUB menu: $DIRECTORY/qos.img ($(wc -c < "$DIRECTORY/qos.img") bytes), entry from $SCRIPT"
