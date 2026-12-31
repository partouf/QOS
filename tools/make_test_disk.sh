#!/bin/sh
# Make Output/test.img: a disk for running the test programs. The QOS
# volume is the flashable one (Output/qos.img, which holds no test
# programs) with TEST_MODULES in its mods/, the FAT32 data partition (tools/make_data_disk.sh) gets the
# test programs (TEST_PROGRAMS in tools/build_lib.sh, and the ports' test/
# programs that ./ports.sh --programs built, such as zexample) in test/,
# marked executable as QOS marks them (an alias NAME~N.QX, clearance 9:
# tools/fat_mark_executable.py). Programs find them as data/test/NAME. The
# other programs, DATA_PROGRAMS and the ports' (data/bin/NAME), go into bin/, which is in $PATH,
# what they read (DATA_SHARE) where it says (share/...):
#
#   tools/make_test_disk.sh && IMG=Output/test.img ./run.sh
#
# The data partition is made once (FRESH=1: anew); after that the QOS part
# and the test programs are written again, so other files there stay.
# ./build.sh NAME of a test program runs it again when Output/test.img is
# there. Needs a full build first; mkfs.fat and mtools as make_data_disk.sh.
# QOS_64=1: Output/test64.img, from the 64-bit image (Output/qos64.img) and
# its test programs and ports (Output/x86_64), the Linux test programs
# built for x86_64 (Docs/LongMode.md).
set -e
cd "$(dirname "$0")/.."
. tools/build_lib.sh
DATA=$((65536 * 512))	# where make_data_disk.sh puts the data partition
export MTOOLS_SKIP_CHECK=1
DISK=$TEST_DISK QOS_IMAGE=$IMAGE tools/make_data_disk.sh
mmd -i "$TEST_DISK@@$DATA" ::/test 2> /dev/null || true
mmd -i "$TEST_DISK@@$DATA" ::/bin 2> /dev/null || true
for program in $DATA_PROGRAMS $TEST_PROGRAMS; do
	[ -f "$OUT/$program.prt" ] || { echo "  $program: not built yet (./build.sh $program)"; continue; }
	path=$(program_file "$program")
	mcopy -o -i "$TEST_DISK@@$DATA" "$OUT/$program.prt" "::/${path#data/}"
done
for module in $TEST_MODULES; do
	if [ -f "$OUT/$module.prt" ]; then
		image_put "$TEST_DISK" "mods/$module" "$module" -m -c 1
	else
		echo "  $module: not built yet (./build.sh $module)"
	fi
done
for pair in $DATA_SHARE; do
	from=${pair%%:*}
	path=${pair#*:}
	parent=""
	for part in $(dirname "$path" | tr '/' ' '); do
		parent="$parent/$part"
		mmd -i "$TEST_DISK@@$DATA" "::$parent" 2> /dev/null || true
	done
	mcopy -o -i "$TEST_DISK@@$DATA" "$from" "::/$path"
done
for recipe in ports/*.sh; do
	for pair in $(sed -n 's/^PORT_PROGRAMS="\(.*\)"/\1/p' "$recipe"); do
		path=${pair#*:}
		name=${path##*/}
		case $path in
		test/* | data/*) [ -f "$OUT/$name.prt" ] && mcopy -o -i "$TEST_DISK@@$DATA" "$OUT/$name.prt" "::/${path#data/}" ;;
		esac
	done
done
# a port's test data (PORT_TEST_DATA: FROM:PATH pairs, test/... or data/..., FROM in the
# port's unpacked sources, or ports/... in QOS's tree; a directory's
# contents go into PATH, made with its parents), when the port has
# been built
for recipe in ports/*.sh; do
	source=$(sed -n 's/^PORT_SOURCE=//p' "$recipe")
	for pair in $(sed -n 's/^PORT_TEST_DATA="\(.*\)"/\1/p' "$recipe"); do
		from=${pair%%:*}
		path=${pair#*:}
		path=${path#data/}	# the data partition's
		case $from in ports/*) file=$from ;; *) file=Output/ports/src/$source/$from ;; esac
		[ -e "$file" ] || continue
		# its directories first (mmd of one that exists fails: fine)
		parent=""
		for part in $(dirname "$path" | tr '/' ' '); do
			parent="$parent/$part"
			mmd -i "$TEST_DISK@@$DATA" "::$parent" 2> /dev/null || true
		done
		if [ -d "$file" ]; then
			mmd -i "$TEST_DISK@@$DATA" "::/$path" 2> /dev/null || true
			mcopy -s -o -i "$TEST_DISK@@$DATA" "$file"/* "::/$path/"
		else
			mcopy -o -i "$TEST_DISK@@$DATA" "$file" "::/$path"
		fi
	done
done
# Linux programs for bin/linux (Src/user/linux/tests), built for this
# machine: of the image's width (bin/linux runs only those)
if [ "$QOS_64" = 1 ]; then
	"${CXX%g++}gcc" -O1 -static -no-pie -nostdlib -ffreestanding -fno-stack-protector -fcf-protection=none -mno-red-zone \
		-o Output/x86_64/linux_syscall Src/user/linux/tests/syscall.c
	mcopy -o -i "$TEST_DISK@@$DATA" Output/x86_64/linux_syscall ::/test/linux_syscall
	for linux_test in glibc exec threads mremap epoll perf avx alarm; do	# with glibc
		"${CXX%g++}gcc" -O1 -static -pthread -w -o "Output/x86_64/linux_$linux_test" "Src/user/linux/tests/$linux_test.c"
		mcopy -o -i "$TEST_DISK@@$DATA" "Output/x86_64/linux_$linux_test" "::/test/linux_$linux_test"
	done
	# reserved address space where memory was unmapped before; MADV_DONTNEED
	for linux_test in reserve advise qosexec; do
		"${CXX%g++}gcc" -O1 -static -pthread -w -o "Output/x86_64/linux_$linux_test" "Src/user/linux/tests/$linux_test.c"
		mcopy -o -i "$TEST_DISK@@$DATA" "Output/x86_64/linux_$linux_test" ::/test/
	done
	# memory writable and executable at once: signed for it, signed without, changed since
	"${CXX%g++}gcc" -O1 -static -pthread -w -o Output/x86_64/linux_jit Src/user/linux/tests/jit.c
	has_signing
	cp Output/x86_64/linux_jit Output/x86_64/linux_nojit
	"$QOSSIGN" sign --allow-jit "$DEVELOPMENT_KEY" Output/x86_64/linux_jit
	"$QOSSIGN" sign "$DEVELOPMENT_KEY" Output/x86_64/linux_nojit
	mcopy -o -i "$TEST_DISK@@$DATA" Output/x86_64/linux_jit Output/x86_64/linux_nojit ::/test/
	"${CXX%g++}gcc" -O1 -static -w -o Output/x86_64/linux_duptest Src/user/duptest/duptest.c
	mcopy -o -i "$TEST_DISK@@$DATA" Output/x86_64/linux_duptest ::/test/linux_dup
	"${CXX%g++}gcc" -O1 -static -w -o Output/x86_64/linux_forktest Src/user/forktest/forktest.c
	mcopy -o -i "$TEST_DISK@@$DATA" Output/x86_64/linux_forktest ::/test/linux_fork
	"${CXX%g++}gcc" -O2 -static -w -o Output/x86_64/linux_fbtest Src/user/fbtest/fbtest.c
	mcopy -o -i "$TEST_DISK@@$DATA" Output/x86_64/linux_fbtest ::/test/linux_fb
	"${CXX%g++}gcc" -O1 -static -w -o Output/x86_64/linux_memfdtest Src/user/memfdtest/memfdtest.c
	mcopy -o -i "$TEST_DISK@@$DATA" Output/x86_64/linux_memfdtest ::/test/linux_memfd
	"${CXX%g++}gcc" -O1 -static -w -o Output/x86_64/linux_unixtest Src/user/unixtest/unixtest.c
	mcopy -o -i "$TEST_DISK@@$DATA" Output/x86_64/linux_unixtest ::/test/linux_unix
	# a dynamic one: the build machine's libwayland-client against QOS's
	# Wayland server; its loader and libraries (ldd's) into linux/, where
	# bin/linux looks (Docs/LinuxPrograms.md, "Dynamic programs"). Needs
	# libwayland-dev and wayland-scanner, else left out.
	if command -v wayland-scanner > /dev/null && [ -f /usr/include/wayland-client.h ]; then
		generated=Output/x86_64/generated/wayland
		mkdir -p "$generated"
		wayland-scanner client-header third_party/wayland/xdg-shell.xml "$generated/xdg-shell-client-protocol.h"
		wayland-scanner private-code third_party/wayland/xdg-shell.xml "$generated/xdg-shell-protocol.c"
		"${CXX%g++}gcc" -O1 -w -I"$generated" -o Output/x86_64/linux_wayland Src/user/linux/tests/wayland.c \
			"$generated/xdg-shell-protocol.c" -lwayland-client
		mcopy -o -i "$TEST_DISK@@$DATA" Output/x86_64/linux_wayland ::/test/linux_wayland
		for directory in /linux /linux/lib64 /linux/lib /linux/lib/x86_64-linux-gnu; do
			mmd -i "$TEST_DISK@@$DATA" "::$directory" 2> /dev/null || true
		done
		ldd Output/x86_64/linux_wayland | while read -r name arrow file rest; do
			case $name in
			/lib64/*) mcopy -o -i "$TEST_DISK@@$DATA" "$name" "::/linux$name" ;;
			*.so*) [ "$arrow" = "=>" ] && mcopy -o -i "$TEST_DISK@@$DATA" "$(readlink -f "$file")" "::/linux/lib/x86_64-linux-gnu/$name" ;;
			esac
		done
	fi
	python3 -I tools/fat_mark_executable.py "$TEST_DISK@@$DATA" test bin linux/lib64
	echo "make_test_disk: $TEST_DISK: QOS from $IMAGE, the test programs in data/test"
	exit 0
fi
for linux_test in sysinfo int80; do
	"${CXX%g++}gcc" -m32 -O1 -static -no-pie -nostdlib -ffreestanding -fno-stack-protector -fcf-protection=none \
		-o "Output/linux_$linux_test" "Src/user/linux/tests/$linux_test.c"
	mcopy -o -i "$TEST_DISK@@$DATA" "Output/linux_$linux_test" "::/test/linux_$linux_test"
done
for linux_test in glibc exec threads; do	# with glibc
	"${CXX%g++}gcc" -m32 -O1 -static -pthread -w -o "Output/linux_$linux_test" "Src/user/linux/tests/$linux_test.c"
	mcopy -o -i "$TEST_DISK@@$DATA" "Output/linux_$linux_test" "::/test/linux_$linux_test"
done
"${CXX%g++}gcc" -m32 -O1 -static -w -o Output/linux_duptest Src/user/duptest/duptest.c
mcopy -o -i "$TEST_DISK@@$DATA" Output/linux_duptest ::/test/linux_dup
"${CXX%g++}gcc" -m32 -O1 -static -w -o Output/linux_forktest Src/user/forktest/forktest.c
mcopy -o -i "$TEST_DISK@@$DATA" Output/linux_forktest ::/test/linux_fork
# <linux/fb.h> for 32 bits includes <asm/...>, which is only there for 64 bits
"${CXX%g++}gcc" -m32 -O2 -static -w -idirafter /usr/include/x86_64-linux-gnu -o Output/linux_fbtest Src/user/fbtest/fbtest.c
mcopy -o -i "$TEST_DISK@@$DATA" Output/linux_fbtest ::/test/linux_fb
"${CXX%g++}gcc" -m32 -O1 -static -w -o Output/linux_memfdtest Src/user/memfdtest/memfdtest.c
mcopy -o -i "$TEST_DISK@@$DATA" Output/linux_memfdtest ::/test/linux_memfd
"${CXX%g++}gcc" -m32 -O1 -static -w -o Output/linux_unixtest Src/user/unixtest/unixtest.c
mcopy -o -i "$TEST_DISK@@$DATA" Output/linux_unixtest ::/test/linux_unix
python3 -I tools/fat_mark_executable.py "$TEST_DISK@@$DATA" test bin
echo "make_test_disk: $TEST_DISK: QOS from Output/qos.img, the test programs in data/test"
