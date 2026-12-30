#!/bin/sh
# Make Output/survey.img: a disk for a machine QOS hasn't run on yet (a
# rented server), to learn what it has. QOS as built (64-bit, for any
# processor) plus sbin/survey (tools/survey.sh, clearance 2), which the module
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
# with SSH_USER=name (1 to 8 characters) and SSH_KEYS=file (the public keys it
# logs in with, a line each) for sshd: that user is made, without a password.
# sbin/probed is left out either way: it answers anyone (Lua, port 7070);
# with NETWORK_CONF sbin/nettermd too (a terminal over telnet, no login).
# A network.conf for a server with a Broadcom BCM5709/5716:
#   loopback 0 127.0.0.1/8
#   bce 0 203.0.113.10/24 gateway 203.0.113.1
# (bce 0 is the first port pci lists, 01:00.0 on a PowerEdge R210 II.)
# ISO=path makes a CD image instead, for a server's virtual media (an iDRAC,
# whose USB disk QOS can't read): GRUB loads memdisk with only the QOS part
# (a disk in memory may be 32MB, the QOS file system's reach), so the
# survey shows on the screen only (its lines that write to data are left
# out; the files would be lost at the next restart). Needs grub-mkrescue
# (BIOS GRUB) and xorriso; MEMDISK=path for memdisk.
# INSTALL=ask (with ISO=) makes the CD an installer that asks (sbin/installer
# --ask, Docs/Installer.md): no survey and no logins, the questions on
# terminal 1, shown: the disk, its partitions, file systems and mounts, the
# first user, the sudo key. CA_BUNDLE=path: the certificate authorities HTTPS
# trusts there (this machine's own list by default). BINDIST_CONF=path: the
# package server's settings, etc/bindist.conf (Src/bindist.conf by default).
# INSTALL=1 (with ISO=) makes the CD an installer too: sbin/installer
# (Src/user/installer, clearance 1) goes into its volume and the survey, of
# clearance 1 then (mods/startup runs it with its file's clearance: the installer's
# raw disk calls, ata::raw_write, are for clearances 0-1), ends by running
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
# data partition. QOS_IMAGE=path starts from another image than the
# build's. QOS_RELEASE=1 for a release image (Docs/Signing.md: build it,
# then tools/sign_release.sh): sbin/installer and sbin/dmesg, which run in
# clearances 1 and 2, are put signed with the release key (the passphrase is
# asked once). Build first:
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

cp "${QOS_IMAGE:-$IMAGE}" "$volume"
# the programs put into sbin/, run with clearances 1-2: signed as the image's own
installer_file=$OUT/installer.prt
dmesg_file=$OUT/dmesg.prt
if [ "$QOS_RELEASE" != 1 ]; then
	ensure_signed "$installer_file"
	ensure_signed "$dmesg_file"
else
	has_signing
	installer_file=Output/survey_installer.prt
	dmesg_file=Output/survey_dmesg.prt
	cp "$OUT/installer.prt" "$installer_file"
	cp "$OUT/dmesg.prt" "$dmesg_file"
	"$QOSSIGN" sign "$RELEASE_KEY" "$installer_file" "$dmesg_file"
fi
sed -e "${PAUSE:+s/^sleep [0-9]*\$/sleep $PAUSE/}" -e "${ISO:+/ \/data\//d}" tools/survey.sh > Output/survey_script.sh
script=sbin/survey
if [ -n "$INSTALL" ] && [ -z "$ISO" ]; then
	echo "make_survey_disk: INSTALL needs ISO= (the installer copies QOS from the CD)" >&2
	exit 1
fi
if [ "$INSTALL" = ask ]; then
	script=sbin/setup
	printf '/sbin/installer --ask\necho "The installer has ended: restart the machine to begin again."\n' > Output/survey_script.sh
elif [ -n "$INSTALL" ]; then
	# the sudo key (Docs/Sudo.md), into the volume the installer copies: its
	# passphrase is shown on terminal 1 only, never on terminal 0 (COM1)
	echo 'echo "=== sudo key"' >> Output/survey_script.sh
	# with clearance 2 (the script runs in 1): etc/sudo_allow is made of clearance 2,
	# as sudod and a later sudokey of clearance 2 expect
	echo 'place clearance 2 /sbin/sudokey' >> Output/survey_script.sh
	echo 'echo "=== install"' >> Output/survey_script.sh
	echo "/sbin/installer${INSTALL_DISK:+ --disk $INSTALL_DISK}$([ "$INSTALL" = erase ] && echo ' --erase')" >> Output/survey_script.sh
fi
if [ -n "$INSTALL" ]; then
	qosfs_run "$volume" put -x -c 1 "$installer_file" sbin/installer
fi
if [ "$INSTALL" = ask ]; then
	qosfs_run "$volume" put "${CA_BUNDLE:-/etc/ssl/certs/ca-certificates.crt}" etc/cacert.pem
	qosfs_run "$volume" put "${BINDIST_CONF:-Src/bindist.conf}" etc/bindist.conf
fi
qosfs_run "$volume" put -x -c "$([ -n "$INSTALL" ] && echo 1 || echo 2)" Output/survey_script.sh "$script"
qosfs_run "$volume" put -x -c 2 "$dmesg_file" sbin/dmesg
rm Output/survey_script.sh
if [ "$QOS_RELEASE" = 1 ]; then
	rm "$installer_file" "$dmesg_file"
fi
if "$QOSFS" "$volume" cat sbin/probed > /dev/null 2>&1; then	# a release image has none
	qosfs_run "$volume" rm sbin/probed
fi
if [ -n "$NETWORK_CONF" ] || [ "$INSTALL" = ask ]; then
	qosfs_run "$volume" rm sbin/nettermd	# a terminal over telnet and UDP, to anyone
fi
if [ -n "$NETWORK_CONF" ]; then
	qosfs_run "$volume" put "$NETWORK_CONF" etc/network.conf
else
	printf '# The survey disk: no network (tools/make_survey_disk.sh)\nloopback 0 127.0.0.1/8\n' > Output/survey_network.conf
	qosfs_run "$volume" put Output/survey_network.conf etc/network.conf
	rm Output/survey_network.conf
fi
if [ -n "$SSH_ALLOW" ] || { [ -n "$SSH_USER" ] && [ -z "$SSH_KEYS" ]; } || { [ -z "$SSH_USER" ] && [ -n "$SSH_KEYS" ]; }; then
	echo "make_survey_disk: SSH needs SSH_USER=name and SSH_KEYS=file (SSH_ALLOW is gone: a key belongs to a user)" >&2
	exit 1
fi
if [ -n "$SSH_USER" ]; then
	if ! printf '%s\n' "$SSH_USER" | grep -Eqx '[a-z_][a-z0-9_-]{0,7}'; then
		echo "make_survey_disk: SSH_USER: 1 to 8 of a-z, 0-9, _ and -, a letter or _ first" >&2
		exit 1
	fi
	accounts=Output/survey_accounts
	{ "$QOSFS" "$volume" cat etc/passwd; echo "$SSH_USER:x:1000:1000::/data/home/$SSH_USER:/bin/sh"; } > "$accounts"
	qosfs_run "$volume" put "$accounts" etc/passwd
	{ "$QOSFS" "$volume" cat etc/group; echo "$SSH_USER:x:1000:"; } > "$accounts"
	qosfs_run "$volume" put "$accounts" etc/group
	rm "$accounts"
	qosfs_run "$volume" mkdir users
	qosfs_run "$volume" put -c 2 "$SSH_KEYS" "users/$SSH_USER.pub"
fi
qosfs_run "$volume" check

if [ -n "$ISO" ]; then
	MEMDISK=${MEMDISK:-/usr/lib/syslinux/memdisk}
	tree=Output/survey_iso
	mkdir -p "$tree/boot/grub"
	cp "$MEMDISK" "$tree/memdisk"
	mv "$volume" "$tree/qos.img"
	cat > "$tree/boot/grub/grub.cfg" <<GRUB
set timeout=3
menuentry "QOS $([ "$INSTALL" = ask ] && echo installation || echo survey)" {
	linux16 /memdisk harddisk
	initrd16 /qos.img
}
GRUB
	grub-mkrescue -o "$ISO" "$tree" > /dev/null 2>&1
	rm "$tree/memdisk" "$tree/qos.img" "$tree/boot/grub/grub.cfg"
	rmdir "$tree/boot/grub" "$tree/boot" "$tree"
	echo "make_survey_disk: $ISO: a CD image for virtual media (QOS in memory, $script on the screen)"
	exit 0
fi
DISK=$SURVEY QOS_IMAGE=$volume FRESH=1 tools/make_data_disk.sh
mmd -i "$SURVEY@@$DATA" ::/survey
rm "$volume"
echo "make_survey_disk: $SURVEY: write it to the machine's disk from sector 0 (dd if=survey.img of=/dev/sdX bs=1M)"
