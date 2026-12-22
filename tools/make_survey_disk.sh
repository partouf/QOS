#!/bin/sh
# Make Output/survey.img: a disk for a machine QOS hasn't run on yet (a
# rented server), to learn what it has. QOS as built (64-bit, for any
# processor) plus sbin/survey (tools/survey.sh, group 2), which the module
# startup runs at boot: lscpu, lspci, partitions, smartctl, ACPI, the boot
# log (dmesg, as sbin/dmesg) on terminal 0, so on the screen and COM1 (an IPMI
# console or Serial-over-LAN), and into files in survey/ on the FAT32 data
# partition, to read from another system after a reboot (mount the second
# partition). Written to the machine's disk from sector 0 (dd), it boots
# from the BIOS (legacy/CSM, not UEFI).
#
# No network by default: etc/network.conf only has the loopback, so QOS
# sends nothing with an address the provider didn't assign. NETWORK_CONF=
# file instead (the provider's address and gateway, network.conf's lines),
# with SSH_ALLOW=file (etc/ssh_allow, the keys that may log in) for sshd.
# sbin/probed is left out either way: it answers anyone (Lua, port 7070);
# with NETWORK_CONF sbin/nettermd too (a terminal over telnet, no login).
# A network.conf for a server with a Broadcom BCM5709/5716 (BCE=1 below):
#   loopback 0 127.0.0.1/8
#   bce 0 203.0.113.10/24 gateway 203.0.113.1
# (bce 0 is the first port pci lists, 01:00.0 on a PowerEdge R210 II.)
# BCE=1 puts the module bce (Docs/Bce.md; built with ./build.sh bce, kept out
# of the images: mods/ is full) into mods/ and its firmware into lib/bce.fw,
# and takes out modules a server has no use for to make room: rtl8139, g19,
# testmod (no other module imports them).
# ISO=path makes a CD image instead, for a server's virtual media (an iDRAC,
# whose USB disk QOS can't read): GRUB loads memdisk with only the QOS part
# (a disk in memory may be 32MB, the QOS file system's reach), so the
# survey shows on the screen only (its lines that write to data are left
# out; the files would be lost at the next restart). Needs grub-mkrescue
# (BIOS GRUB) and xorriso; MEMDISK=path for memdisk.
# INSTALL=1 (with ISO=) makes the CD an installer too: sbin/installer
# (Src/user/installer) goes into its volume and the survey ends by running
# it: QOS written onto the machine's only disk (it refuses when there are
# several, and leaves one with partitions alone), with nothing needed from
# a keyboard; INSTALL=erase installs over partitions too (--erase);
# INSTALL_DISK=N picks disk N (partitions' numbers) where there are several. The
# installed QOS has no sbin/survey or sbin/installer (they are removed
# before the volume is copied) and no data partition. Before the installer
# the survey runs sbin/sudokey: the installed QOS has a sudo key
# (Docs/Sudo.md), whose passphrase is shown once, on terminal 1 (Alt+F2).
# PAUSE=SECONDS for every pause of the survey (they let COM1 catch up; in
# QEMU, whose port is fast, PAUSE=1 does). DATA_MB (default 64) sizes the
# data partition. Build first:
# QOS_64=1 ./build.sh startup dmesg installer (and what else changed).
set -e
cd "$(dirname "$0")/.."
: "${QOS_64:=1}"
export QOS_64
. tools/build_lib.sh

SURVEY=${SURVEY:-Output/survey.img}
volume=Output/survey_qos.img
DATA=$((65536 * 512))	# where make_data_disk.sh puts the data partition
export MTOOLS_SKIP_CHECK=1

cp "$IMAGE" "$volume"
sed -e "${PAUSE:+s/^sleep [0-9]*\$/sleep $PAUSE/}" -e "${ISO:+/ \/data\//d}" tools/survey.sh > Output/survey_script.sh
if [ -n "$INSTALL" ]; then
	if [ -z "$ISO" ]; then
		echo "make_survey_disk: INSTALL needs ISO= (the installer copies QOS from the CD)" >&2
		exit 1
	fi
	# the sudo key (Docs/Sudo.md), into the volume the installer copies: its
	# passphrase is shown on terminal 1 only, never on terminal 0 (COM1)
	echo 'echo "=== sudo key"' >> Output/survey_script.sh
	echo '/sbin/sudokey' >> Output/survey_script.sh
	echo 'echo "=== install"' >> Output/survey_script.sh
	echo "/sbin/installer${INSTALL_DISK:+ --disk $INSTALL_DISK}$([ "$INSTALL" = erase ] && echo ' --erase')" >> Output/survey_script.sh
	qosfs_run "$volume" put -x -g 2 "$OUT/installer.prt" sbin/installer
fi
qosfs_run "$volume" put -x -g 2 Output/survey_script.sh sbin/survey
qosfs_run "$volume" put -x -g 2 "$OUT/dmesg.prt" sbin/dmesg
rm Output/survey_script.sh
qosfs_run "$volume" rm sbin/probed
if [ -n "$BCE" ]; then
	if [ ! -f "$OUT/bce.prt" ] || [ ! -f "$OUT/bce.fw" ]; then
		echo "make_survey_disk: BCE needs $OUT/bce.prt and $OUT/bce.fw: QOS_64=1 ./build.sh bce" >&2
		exit 1
	fi
	for unused in rtl8139 g19 testmod; do
		qosfs_run "$volume" rm "mods/$unused"
	done
	qosfs_run "$volume" put -m -g 1 --grow "$OUT/bce.prt" mods/bce
	qosfs_run "$volume" put -g 1 --grow "$OUT/bce.fw" lib/bce.fw
fi
if [ -n "$NETWORK_CONF" ]; then
	qosfs_run "$volume" put "$NETWORK_CONF" etc/network.conf
	qosfs_run "$volume" rm sbin/nettermd	# a terminal over telnet and UDP, to anyone
else
	printf '# The survey disk: no network (tools/make_survey_disk.sh)\nloopback 0 127.0.0.1/8\n' > Output/survey_network.conf
	qosfs_run "$volume" put Output/survey_network.conf etc/network.conf
	rm Output/survey_network.conf
fi
if [ -n "$SSH_ALLOW" ]; then
	qosfs_run "$volume" put "$SSH_ALLOW" etc/ssh_allow
fi
qosfs_run "$volume" check

if [ -n "$ISO" ]; then
	MEMDISK=${MEMDISK:-/usr/lib/syslinux/memdisk}
	tree=Output/survey_iso
	mkdir -p "$tree/boot/grub"
	cp "$MEMDISK" "$tree/memdisk"
	mv "$volume" "$tree/qos.img"
	cat > "$tree/boot/grub/grub.cfg" <<'GRUB'
set timeout=3
menuentry "QOS survey" {
	linux16 /memdisk harddisk
	initrd16 /qos.img
}
GRUB
	grub-mkrescue -o "$ISO" "$tree" > /dev/null 2>&1
	rm "$tree/memdisk" "$tree/qos.img" "$tree/boot/grub/grub.cfg"
	rmdir "$tree/boot/grub" "$tree/boot" "$tree"
	echo "make_survey_disk: $ISO: a CD image for virtual media (QOS in memory, the survey on the screen)"
	exit 0
fi
DISK=$SURVEY QOS_IMAGE=$volume FRESH=1 tools/make_data_disk.sh
mmd -i "$SURVEY@@$DATA" ::/survey
rm "$volume"
echo "make_survey_disk: $SURVEY: write it to the machine's disk from sector 0 (dd if=survey.img of=/dev/sdX bs=1M)"
