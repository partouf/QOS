# Shared by compile.sh (the full build) and build.sh (one part at a time):
# the tools and flags, the qosfs check, the build functions and the lists
# of modules, programs and data files. Source it from the repository root
# with set -e; it sets ROOT.

ROOT=$(pwd)

NASM=${NASM:-/opt/compiler-explorer/nasm-2.16.01/bin/nasm}
LD=${LD:-ld}
OBJCOPY=${OBJCOPY:-objcopy}
OBJDUMP=${OBJDUMP:-objdump}
STRIP=${STRIP:-strip}
NM=${NM:-nm}
CXXFILT=${CXXFILT:-c++filt}
INC="-iSrc/include/"
. tools/cxxflags.sh

mkdir -p Output/obj

# tools/qosfs writes the directories and files into the image. It isn't
# built here: build it with its own CMake files (see tools/qosfs/CMakeLists.txt)
# or point QOSFS at a built one.
QOSFS=${QOSFS:-Output/qosfs/qosfs}
if [ ! -x "$QOSFS" ]; then
	echo "error: qosfs not found at $QOSFS: build it with" >&2
	echo "  cmake -S tools/qosfs -B Output/qosfs -G Ninja && cmake --build Output/qosfs" >&2
	echo "or set QOSFS=path/to/qosfs" >&2
	exit 1
fi

# Every C++ compile of a run is recorded in COMPILE_DB (record_compile);
# compile.sh turns it into Output/compile_commands.json for editors (VS
# Code's C/C++ extension, clangd). Each .cpp keeps the flags of the part
# it was first compiled for (common files: stage 2's). The caller sets
# COMPILE_DB and empties it.
# record_compile SOURCE OBJECT COMPILER-ARGUMENT...
record_compile() {
	src=$1; obj=$2; shift 2
	grep -qF "\"file\": \"$ROOT/$src\"" "$COMPILE_DB" && return 0
	# shellcheck disable=SC2116,SC2086
	printf '  {"directory": "%s", "file": "%s", "output": "%s", "command": "%s"},\n' \
		"$ROOT" "$ROOT/$src" "$ROOT/$obj" "$(echo $CXX "$@" -c "$src" -o "$obj")" >> "$COMPILE_DB"
}

# The headers in Src/cpp/include/qos/ are divided by who may use them:
#   qos/          the basics (qos.h, memory.h, string.h, io.h, cpuid.h, vga.h, uart.h, idt.h)
#   qos/abi/      contracts between two sides (boot_info, arguments, syscall, module_api)
#   qos/storage/  disks and file systems (stage 2 and modules)
#   qos/boot/     stage 2 only
#   qos/kernel/   QKernel only
#   qos/user/     user programs only
#   qos/modules/  the modules' interfaces, plain C++ (modules and programs)
# check_includes DIRS -- FORBIDDEN...: fail if a file under DIRS includes a
# header from one of the FORBIDDEN directories
check_includes() {
	dirs=""
	while [ "$1" != "--" ]; do dirs="$dirs $1"; shift; done
	shift
	for forbidden in "$@"; do
		# shellcheck disable=SC2086
		found=$(grep -rnE "#include \"qos/$forbidden" $dirs 2>/dev/null || true)
		if [ -n "$found" ]; then
			echo "error: layering: these may not include qos/$forbidden:" >&2
			echo "$found" >&2
			exit 1
		fi
	done
}
# check_layering: every rule above (fails with the file and line)
check_layering() {
	QOS_INCLUDE=Src/cpp/include/qos
	check_includes Src/user -- kernel/ boot/ storage/
	check_includes Src/cpp/kernel -- user/ boot/
	check_includes Src/cpp/stage2 -- kernel/ user/
	check_includes Src/cpp/common Src/modules -- kernel/ user/ boot/
	check_includes $QOS_INCLUDE/*.h $QOS_INCLUDE/abi $QOS_INCLUDE/storage -- kernel/ user/ boot/
	check_includes $QOS_INCLUDE/kernel -- user/ boot/
	check_includes $QOS_INCLUDE/user -- kernel/ boot/ storage/
	check_includes $QOS_INCLUDE/modules -- ""
}

# link_program NAME ENTRY.asm|- SCRIPT.ld SOURCE...
# Compiles every .cpp in the source dirs (or a SOURCE that is a .cpp file)
# to Output/obj/NAME/, assembles
# the entry code (none with -), links with the script and writes Output/NAME.elf,
# .map (link map), .lst (disassembly), .gc (sections --gc-sections
# removed because nothing uses them) and .prt (flat binary). Only the
# objects built now are linked, so stale objects are harmless. Extra ld
# arguments (libraries, options) can be passed in LINK_EXTRA, extra
# compiler arguments in COMPILE_EXTRA, other compiler flags than
# $QOS_FLAGS in COMPILE_FLAGS.
link_program() {
	name=$1; entry=$2; script=$3; shift 3
	mkdir -p "Output/obj/$name"
	objs=""
	if [ "$entry" != "-" ]; then
		objs="Output/obj/$name/entry.o"
		$NASM -f elf32 $INC "$entry" -o "Output/obj/$name/entry.o"
	fi
	for source in "$@"; do
		if [ -d "$source" ]; then sources="$source/*.cpp"; else sources="$source"; fi
		for src in $sources; do
			obj="Output/obj/$name/$(basename "${src%.cpp}").o"
			# shellcheck disable=SC2086
			$CXX -c ${COMPILE_FLAGS:-$QOS_FLAGS} $COMPILE_EXTRA $CXXFLAGS "$src" -o "$obj"
			# shellcheck disable=SC2086
			record_compile "$src" "$obj" ${COMPILE_FLAGS:-$QOS_FLAGS} $COMPILE_EXTRA $CXXFLAGS
			objs="$objs $obj"
		done
	done
	# shellcheck disable=SC2086
	$LD -m elf_i386 -T "$script" -Map "Output/$name.map" \
		--gc-sections --print-gc-sections -o "Output/$name.elf" $objs $LINK_EXTRA 2> "Output/$name.gc" ||
		{ cat "Output/$name.gc" >&2; exit 1; }
	$OBJCOPY -O binary "Output/$name.elf" "Output/$name.prt"
	$OBJDUMP -d -M intel -C "Output/$name.elf" > "Output/$name.lst"
}

# import_library NAME OBJECT...
# Writes the import library Output/libNAME.so (soname NAME) of the exports
# in the objects (a module's, or QKernel's: the module events), which
# programs and modules link against: a stub shared library that only defines
# the exported symbols (each one a ud2), so ld turns a program's calls to
# them into PLT calls with R_386_JUMP_SLOT relocations that QKernel
# resolves when it loads the program. The exports are found in the
# module's objects: export_function<f> instantiates
# qos::module_api::detail::Function<&f, R (*)(parameters)>::invoke, which
# demangles to f's name and parameters ("testmod::add(unsigned int,
# unsigned int)"); the module's defined function that demangles to
# exactly that gives the mangled name. (The mangled invoke symbol does
# contain f's mangled name, but with substitutions that belong to the
# surrounding name, so it can't simply be cut out.) Only functions in the
# namespace NAME count, so one set of objects (QKernel's) can hold several
# modules.
import_library() {
	name=$1; shift
	objs="$*"
	mkdir -p "Output/obj/$name"
	# shellcheck disable=SC2086
	wanted=$($NM --defined-only $objs | awk '{print $3}' | grep '^_ZN3qos10module_api6detail8FunctionI' |
		$CXXFILT | sed -n 's/^qos::module_api::detail::Function<&\([^,]*\), [^(]*(\*)(\(.*\))>::invoke(.*$/\1(\2)/p' |
		grep "^$name::" | sort -u)
	exports=""
	: > "Output/obj/$name/imports.asm"
	# shellcheck disable=SC2086
	for symbol in $($NM --defined-only $objs | awk '$2 == "T" {print $3}' | sort -u); do
		if echo "$wanted" | grep -qxF -- "$($CXXFILT "$symbol")"; then
			exports="$exports $symbol"
			printf 'global %s:function\n%s:\n\tud2\n' "$symbol" "$symbol" >> "Output/obj/$name/imports.asm"
		fi
	done
	if [ "$(echo "$wanted" | grep -c .)" != "$(echo $exports | wc -w)" ]; then
		echo "error: $name exports functions it doesn't define:" >&2
		echo "$wanted" >&2
		exit 1
	fi
	$NASM -f elf32 "Output/obj/$name/imports.asm" -o "Output/obj/$name/imports.o"
	$LD -m elf_i386 -shared -soname "$name" -o "Output/lib$name.so" "Output/obj/$name/imports.o"
	echo "  $name exports: $exports"
}

# link_module NAME SOURCE...
# A ring 0 module: every .cpp in the source dirs (or a SOURCE that is a
# .cpp file), plus its own copy of
# memcpy/memcmp/... (Src/cpp/common/memory.cpp: g++ and the standard
# headers call them, e.g. std::string_view's ==) and of std::terminate /
# __cxa_pure_virtual (cxxabi.cpp: e.g. string_view::substr's range check) and
# of qos::SpinLock (spinlock.cpp; ld drops it where unused), compiled
# position-independent (-fPIE) and linked as a self-contained PIE (no libraries, entry
# qos_module), stripped to Output/NAME.prt. QKernel's loader
# (qos::module) relocates it. A module that uses another module's exports
# is linked against that module's import library (LINK_EXTRA, with -z now);
# the loader binds those imports straight to the exported functions.
#
# Also writes the module's import library (import_library above).
link_module() {
	name=$1; shift
	mkdir -p "Output/obj/$name"
	objs=""
	sources=""
	for source in "$@"; do
		if [ -d "$source" ]; then sources="$sources $source/*.cpp"; else sources="$sources $source"; fi
	done
	for src in $sources Src/cpp/common/memory.cpp Src/cpp/common/cxxabi.cpp Src/cpp/common/spinlock.cpp; do
		obj="Output/obj/$name/$(basename "${src%.cpp}").o"
		# shellcheck disable=SC2086
		$CXX -c $QOS_FLAGS -fPIE $CXXFLAGS "$src" -o "$obj"
		# shellcheck disable=SC2086
		record_compile "$src" "$obj" $QOS_FLAGS -fPIE $CXXFLAGS
		objs="$objs $obj"
	done
	# shellcheck disable=SC2086
	$LD -m elf_i386 -pie --no-dynamic-linker -z separate-code -z noexecstack \
		-e qos_module -Map "Output/$name.map" \
		--gc-sections --print-gc-sections -o "Output/$name.elf" $objs $LINK_EXTRA 2> "Output/$name.gc" ||
		{ cat "Output/$name.gc" >&2; exit 1; }
	$OBJDUMP -d -M intel -C "Output/$name.elf" > "Output/$name.lst"
	$STRIP --strip-all "Output/$name.elf" -o "Output/$name.prt"

	# shellcheck disable=SC2086
	import_library "$name" $objs
}

# sectors NAME: size of Output/NAME.prt in whole sectors, padding it to that
sectors() {
	size=$(wc -c < "Output/$1.prt")
	count=$(( (size + 511) / 512 ))
	truncate -s $((count * 512)) "Output/$1.prt"
}

# The QKernel part: link it, then the import libraries of its own modules
# (events, debug, programs, modules and acpi) from its objects
build_kernel() {
	$NASM $INC Src/Root/ap_start.asm -o Output/ap_start.bin	# embedded by qkernel.asm
	link_program qkernel Src/Root/qkernel.asm Src/Root/qkernel.ld Src/cpp/common Src/cpp/kernel
	kernel_objs=$objs
	for kernel_module in $KERNEL_MODULES; do
		# shellcheck disable=SC2086
		import_library "$kernel_module" $kernel_objs
	done
}
KERNEL_MODULES="events debug programs modules acpi"

# The modules (Src/modules/NAME, file mods/NAME), in build order: a module
# after those whose import libraries it links against. To add one: a case
# in build_module and its name here.
MODULES="testmod serial ata fs channels startup"
build_module() {
	imports="-z now --hash-style=sysv --as-needed"
	case $1 in
	testmod) link_module testmod Src/modules/testmod ;;
	serial) link_module serial Src/modules/serial ;;
	ata) LINK_EXTRA="$imports Output/libevents.so" link_module ata Src/modules/ata ;;
	fs) LINK_EXTRA="$imports Output/libata.so Output/libevents.so Output/libdebug.so" \
		link_module fs Src/modules/fs Src/cpp/common/qos_fs.cpp ;;
	channels) LINK_EXTRA="$imports Output/libfs.so Output/libevents.so Output/libdebug.so Output/libprograms.so" \
		link_module channels Src/modules/channels ;;
	startup) LINK_EXTRA="$imports Output/libprograms.so" link_module startup Src/modules/startup ;;
	*) echo "error: no module $1 (add it to build_module and MODULES in tools/build_lib.sh)" >&2; exit 1 ;;
	esac
}

# Programs are compiled hosted (QOS_PROGRAM_FLAGS, see tools/cxxflags.sh),
# get the runtime (crt0, heap, the std::__throw_* functions) and their own
# copy of memcpy/memcmp/... and strlen (g++ and the standard headers call
# them), see Src/user/include ahead of
# the system headers (QOS's own
# <filesystem>, ...) and link against the import libraries of the modules: dynamic
# executables (PT_DYNAMIC), no interpreter, every import bound at load
# (-z now), DT_NEEDED only for the modules a program uses (--as-needed)
# build_program NAME DIR: the program in DIR (every .cpp in it), stored as
# a stripped ELF file Output/NAME.prt (QKernel's loader maps its segments)
# libgcc (static, freestanding: 64-bit division and the like, e.g. for
# std::to_chars of a 64-bit number), which -nostdlib leaves out
LIBGCC=$($CXX -m32 -print-libgcc-file-name)
AR=${AR:-ar}
PROGRAM_INCLUDES="-I$ROOT/Src/user/include -I$ROOT/third_party/fmt/include"

# build_posix_library: Output/libposix.a, the C library parts of
# Src/user/posix (<stdio.h> of Src/user/include, errno), static: linked
# into every program, which gets only the members it uses. Rebuilt when it
# is missing or older than a source or a header it could use, and when
# POSIX_LIBRARY_REBUILD is set (compile.sh: once per run, so its files are
# in compile_commands.json).
build_posix_library() {
	if [ -z "$POSIX_LIBRARY_REBUILD" ] && [ -f Output/libposix.a ] && [ -z "$(find Src/user/posix Src/user/include Src/cpp/include/qos/user \
		Src/cpp/include/qos/modules -newer Output/libposix.a -print -quit)" ]; then
		return
	fi
	mkdir -p Output/obj/posix
	posix_objs=""
	for src in Src/user/posix/*.cpp; do
		obj="Output/obj/posix/$(basename "${src%.cpp}").o"
		# shellcheck disable=SC2086
		$CXX -c $QOS_PROGRAM_FLAGS $PROGRAM_INCLUDES $CXXFLAGS "$src" -o "$obj"
		# shellcheck disable=SC2086
		record_compile "$src" "$obj" $QOS_PROGRAM_FLAGS $PROGRAM_INCLUDES $CXXFLAGS
		posix_objs="$posix_objs $obj"
	done
	printf '!<arch>\n' > Output/libposix.a	# an empty archive (no stale members)
	# shellcheck disable=SC2086
	$AR rcs Output/libposix.a $posix_objs
	POSIX_LIBRARY_REBUILD=""
}

build_program() {
	build_posix_library
	COMPILE_FLAGS="$QOS_PROGRAM_FLAGS" COMPILE_EXTRA="$PROGRAM_INCLUDES" \
	LINK_EXTRA="--no-dynamic-linker -z now --hash-style=sysv Output/libposix.a --as-needed Output/libtestmod.so Output/libata.so Output/libfs.so Output/libchannels.so Output/libmodules.so Output/libserial.so Output/libacpi.so $LIBGCC" \
		link_program "$1" - Src/user/user.ld "$2" Src/user/runtime Src/cpp/common/memory.cpp Src/cpp/common/string.cpp
	$STRIP --strip-all "Output/$1.elf" -o "Output/$1.prt"
}

# The programs (Src/user/NAME, file bin/NAME, executable). To add one:
# its name here, then ./build.sh NAME (QKernel reads programs from the
# disk through the module fs).
PROGRAMS="hello ls motd evtest fstest echo lsmod cat lsacpi typing primes heaptest fattest stdiotest"
# program_file NAME: its name in bin (hello is bin/Hello)
program_file() {
	case $1 in
	hello) echo Hello ;;
	*) echo "$1" ;;
	esac
}

# The data files: Src/NAME as etc/NAME, stored as they are. primesN.txt:
# one byte each, so each has a sector that bin/primes can write its result
# into (QOS can't create files yet)
DATA_FILES="motd.txt fstest.dat primes1.txt primes2.txt primes3.txt primes4.txt"
build_data() {
	for data_file in $DATA_FILES; do
		cp "Src/$data_file" "Output/$data_file.prt"
	done
}

# image_put IMAGE PATH PART [OPTION...]: Output/PART.prt as file PATH of
# IMAGE (options for qosfs put: -x, --grow, --force); its output indented,
# and a failure stops the build (sh has no pipefail)
image_put() {
	put_image=$1; put_path=$2; put_part=$3; shift 3
	qosfs_run "$put_image" put "$@" "Output/$put_part.prt" "$put_path"
}
# qosfs_run IMAGE COMMAND...
qosfs_run() {
	qosfs_image=$1; shift
	qosfs_output=$("$QOSFS" "$qosfs_image" "$@" 2>&1) || {
		echo "$qosfs_output" >&2
		echo "error: qosfs $qosfs_image $*" >&2
		exit 1
	}
	echo "$qosfs_output" | sed 's/^/  /'
}
