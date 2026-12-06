#!/bin/sh
# Make the FAT16 test images (Docs/Fat16.md), with the same files in both:
#   Output/fat16.img      16MB, no partitions (what mkfs.fat on a file makes)
#   Output/fat16_mbr.img  18MB, an MBR with one FAT16 partition (type 0x06)
#                         from sector 2048
#   Output/qos_fat16.img  16MB, no partitions: QOS's own files (mods/, bin/,
#                         etc/ as in Output/qos.img, from the built parts
#                         Output/*.prt: build them first), plus the
#                         test files below (for bin/fattest)
#   Output/qos_fat16_small.img  the same in about 2.5MB, clusters of 512
#                         bytes, and padding.bin, which leaves about 100KB
#                         free: small enough to fill (bin/fattest fill)
# Boot QOS with one as the second disk: FAT=Output/fat16.img ./run.sh. The
# module fs then serves every file from it (Docs/Fat16.md).
#
# Needs mkfs.fat (dosfstools) and mtools. Without mtools on PATH, the
# Ubuntu package is downloaded and unpacked into Output/mtools (apt-get
# download: no root needed, nothing installed).
#
# The files:
#   hello.txt                 "Hello from FAT16\n" (lower case: a long name or
#                             the lower case flags, as mtools decides)
#   UPPER.TXT                 a plain 8.3 name
#   empty.txt                 0 bytes (first cluster 0)
#   pattern.bin               20000 bytes, byte i = (i + i / 256) & 255
#                             (several clusters of 2KB)
#   A long file name.txt      a long name only
#   docs/readme.txt           in a subdirectory
#   docs/deeper/note.txt      two levels down
#   par1.bin .. par3.bin      empty (bin/fattest grow: one per processor)
set -e
cd "$(dirname "$0")/.."

if ! command -v mcopy > /dev/null; then
	if [ ! -x Output/mtools/root/usr/bin/mcopy ]; then
		mkdir -p Output/mtools
		(cd Output/mtools && apt-get download mtools && dpkg-deb -x mtools_*.deb root)
	fi
	PATH="$PWD/Output/mtools/root/usr/bin:$PATH"
fi
MKFS_FAT=${MKFS_FAT:-$(command -v mkfs.fat || echo /usr/sbin/mkfs.fat)}
export MTOOLS_SKIP_CHECK=1	# the images have no real geometry

files=Output/fat16_files
mkdir -p "$files/docs/deeper"
printf 'Hello from FAT16\n' > "$files/hello.txt"
printf 'A plain 8.3 name\n' > "$files/UPPER.TXT"
: > "$files/empty.txt"
python3 -c 'import sys; sys.stdout.buffer.write(bytes((i + i // 256) & 255 for i in range(20000)))' > "$files/pattern.bin"
printf 'Only a long name\n' > "$files/A long file name.txt"
printf 'readme in a subdirectory\n' > "$files/docs/readme.txt"
printf 'two levels down\n' > "$files/docs/deeper/note.txt"

# put_files IMAGE: the files above into the FAT volume IMAGE (mtools syntax,
# IMAGE@@offset for a partition)
put_files() {
	mcopy -i "$1" "$files/hello.txt" "$files/UPPER.TXT" "$files/empty.txt" "$files/pattern.bin" \
		"$files/A long file name.txt" ::/
	mmd -i "$1" ::/docs ::/docs/deeper
	mcopy -i "$1" "$files/docs/readme.txt" ::/docs/
	mcopy -i "$1" "$files/docs/deeper/note.txt" ::/docs/deeper/
	for n in 1 2 3; do
		mcopy -i "$1" "$files/empty.txt" "::/par$n.bin"
	done
}

# Without partitions
image=Output/fat16.img
: > "$image"
truncate -s 16M "$image"
"$MKFS_FAT" -F 16 -n QOSTEST -i 51051051 "$image" > /dev/null
put_files "$image"

# With an MBR: one partition from sector 2048 to the end, type 0x06
image=Output/fat16_mbr.img
: > "$image"
truncate -s 18M "$image"
echo 'start=2048, type=6' | sfdisk --quiet "$image"
"$MKFS_FAT" -F 16 -n QOSMBR -i 51051052 --offset 2048 "$image" $((17 * 1024)) > /dev/null	# KB: the partition, to the end
put_files "$image@@1M"

# put_system IMAGE: QOS's own files into IMAGE, by the lists compile.sh
# uses, and the test files too (bin/fattest reads them)
put_system() {
	mmd -i "$1" ::/mods ::/bin ::/etc
	(
		. tools/build_lib.sh
		for module in $MODULES; do
			mcopy -i "$1" "Output/$module.prt" "::/mods/$module"
		done
		for program in $PROGRAMS; do
			mcopy -i "$1" "Output/$program.prt" "::/bin/$(program_file "$program")"
		done
		for data_file in $DATA_FILES; do
			mcopy -i "$1" "Src/$data_file" "::/etc/$data_file"
		done
	)
	put_files "$1"
}

image=Output/qos_fat16.img
: > "$image"
truncate -s 16M "$image"
"$MKFS_FAT" -F 16 -n QOSSYSTEM -i 51051053 "$image" > /dev/null
put_system "$image"

# As small as FAT16 goes, about 2.5MB with clusters of one sector (4085
# clusters at least): for filling the volume (bin/fattest fill)
image=Output/qos_fat16_small.img
: > "$image"
truncate -s 2560K "$image"
"$MKFS_FAT" -F 16 -s 1 -n QOSSMALL -i 51051054 "$image" > /dev/null
put_system "$image"
# padding.bin takes all but about 100KB, so filling the rest is quick
# (writing to FAT goes at about 11KB/s: a flush after every sector)
free=$(mdir -i "$image" ::/ | grep 'bytes free' | tr -dc '0-9')
if [ -z "$free" ] || [ "$free" -le $((200 * 1024)) ]; then
	echo "error: $image: free space not found or too small ('$free')" >&2
	exit 1
fi
: > "$files/padding.bin"
truncate -s $((free - 100 * 1024)) "$files/padding.bin"
mcopy -i "$image" "$files/padding.bin" ::/padding.bin

echo "Output/fat16.img and Output/fat16_mbr.img:"
mdir -i Output/fat16.img -/ ::/
