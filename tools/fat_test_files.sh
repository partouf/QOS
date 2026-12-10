# The test files of the FAT images (sourced by tools/make_fat16.sh and
# tools/make_fat32.sh, from the repository's root): the same files in
# every image, which test/fattest reads and changes. Defines put_files and
# put_system, puts mtools on PATH and sets MKFS_FAT.
#
# The files (their contents are what test/fattest expects, also on FAT32):
#   hello.txt                 "Hello from FAT16\n" (lower case: a long name or
#                             the lower case flags, as mtools decides)
#   UPPER.TXT                 a plain 8.3 name
#   empty.txt                 0 bytes (first cluster 0)
#   pattern.bin               20000 bytes, byte i = (i + i / 256) & 255
#                             (several clusters of 2KB)
#   A long file name.txt      a long name only
#   docs/readme.txt           in a subdirectory
#   docs/deeper/note.txt      two levels down
#   par1.bin .. par3.bin      empty (test/fattest grow: one per processor)
#
# Needs mkfs.fat (dosfstools) and mtools. Without mtools on PATH, the
# Ubuntu package is downloaded and unpacked into Output/mtools (apt-get
# download: no root needed, nothing installed).

if ! command -v mcopy > /dev/null; then
	if [ ! -x Output/mtools/root/usr/bin/mcopy ]; then
		mkdir -p Output/mtools
		(cd Output/mtools && apt-get download mtools && dpkg-deb -x mtools_*.deb root)
	fi
	PATH="$PWD/Output/mtools/root/usr/bin:$PATH"
fi
MKFS_FAT=${MKFS_FAT:-$(command -v mkfs.fat || echo /usr/sbin/mkfs.fat)}
export MTOOLS_SKIP_CHECK=1	# the images have no real geometry

files=Output/fat_files
mkdir -p "$files/docs/deeper"
printf 'Hello from FAT16\n' > "$files/hello.txt"
printf 'A plain 8.3 name\n' > "$files/UPPER.TXT"
: > "$files/empty.txt"
python3 -I -c 'import sys; sys.stdout.buffer.write(bytes((i + i // 256) & 255 for i in range(20000)))' > "$files/pattern.bin"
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

# put_system IMAGE: QOS's own files into IMAGE, by the lists compile.sh
# uses (programs in bin/, the daemons in sbin/, the test programs in test/ as program_file says),
# and the test files too (test/fattest reads them)
put_system() {
	mmd -i "$1" ::/mods ::/bin ::/sbin ::/etc ::/test
	(
		. tools/build_lib.sh
		for module in $MODULES; do
			mcopy -i "$1" "Output/$module.prt" "::/mods/$module"
			mattrib -i "$1" +s "::/mods/$module"	# SYSTEM: QOS's module flag
		done
		for program in $PROGRAMS $TEST_PROGRAMS; do
			mcopy -i "$1" "Output/$program.prt" "::/$(program_file "$program")"
		done
		for data_file in $DATA_FILES; do
			mcopy -i "$1" "Src/$data_file" "::/etc/$data_file"
		done
	)
	# the programs marked executable as QOS marks them (an alias NAME~N.QX)
	python3 -I tools/fat_mark_executable.py "$1" bin sbin test > /dev/null
	put_files "$1"
}

# fill_but IMAGE KB: padding.bin into IMAGE, taking all of its free space but
# about KB (test/fattest fill then has little to fill)
fill_but() {
	free=$(mdir -i "$1" ::/ | grep 'bytes free' | tr -dc '0-9')
	if [ -z "$free" ] || [ "$free" -le $(($2 * 2048)) ]; then
		echo "error: $1: free space not found or too small ('$free')" >&2
		exit 1
	fi
	: > "$files/padding.bin"
	truncate -s $((free - $2 * 1024)) "$files/padding.bin"
	mcopy -i "$1" "$files/padding.bin" ::/padding.bin
}
