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

# store_elf NAME: Output/NAME.elf as Output/NAME.prt, the file put on the
# disk (programs, modules): as it is, with its symbols and debug
# information, or with STRIP_PARTS=1 stripped (--strip-all: only what the
# loader needs, about half the size); signed with the development key
# (sign_part)
store_elf() {
	if [ -n "$STRIP_PARTS" ]; then
		$STRIP --strip-all "$OUT/$1.elf" -o "$OUT/$1.prt"
	else
		cp "$OUT/$1.elf" "$OUT/$1.prt"
	fi
	sign_part "$OUT/$1.prt"
}

# Signatures (Docs/Signing.md). QOS_RELEASE=1: a release image (QKernel
# refuses what isn't signed with a release key: tools/cxxflags.sh; the key
# file lists only release keys; no probe, no probed). The keys are in
# $SIGNING_KEYS; tools/qossign signs. Every build signs what it stores
# with the development key, made by the first build that needs it; a
# release image is signed afterwards with tools/sign_release.sh.
QOS_RELEASE=${QOS_RELEASE:-0}
SIGNING_KEYS=${QOS_SIGNING_KEYS:-$HOME/.config/qos/signing}
DEVELOPMENT_KEY=$SIGNING_KEYS/development.key
RELEASE_KEY=$SIGNING_KEYS/release.key
QOSSIGN=${QOSSIGN:-Output/qossign/qossign}
# has_signing: qossign built (with its own CMake files, the first time) and
# the development key made
has_signing() {
	if [ ! -x "$QOSSIGN" ]; then
		echo "  qossign (tools/qossign)"
		cmake -S tools/qossign -B Output/qossign -G Ninja > /dev/null && cmake --build Output/qossign > /dev/null || {
			echo "error: tools/qossign doesn't build" >&2
			exit 1
		}
	fi
	if [ ! -f "$DEVELOPMENT_KEY" ]; then
		mkdir -p "$SIGNING_KEYS"
		chmod 700 "$SIGNING_KEYS"
		echo "  a new development key: $DEVELOPMENT_KEY"
		"$QOSSIGN" keygen development "$DEVELOPMENT_KEY" > /dev/null || exit 1
	fi
}
# signing_options FILE: --allow-jit for bin/linux, which hands that on only
# to Linux programs signed for it (Docs/Signing.md)
signing_options() {
	case ${1##*/} in
	linux.prt) echo --allow-jit ;;
	esac
}
# sign_part FILE: signed with the development key
sign_part() {
	has_signing
	# shellcheck disable=SC2046
	"$QOSSIGN" sign $(signing_options "$1") "$DEVELOPMENT_KEY" "$1" || {
		echo "error: can't sign $1" >&2
		exit 1
	}
}
# ensure_signed FILE: FILE validly signed with a key the image trusts, or
# signed now with the development key: a part built before signing existed
# (or signed with another key since) doesn't go into an image unsigned
ensure_signed() {
	has_signing
	[ -f "$OUT/trusted_keys.prt" ] || build_trusted_keys
	"$QOSSIGN" check "$OUT/trusted_keys.prt" "$1" > /dev/null 2>&1 || sign_part "$1"
}
# build_trusted_keys: $OUT/trusted_keys.prt, the image's etc/trusted_keys
# (put with -c 0): the development key and the release key (if there is
# one), on a release image only the release key
build_trusted_keys() {
	has_signing
	{
		echo "# The keys QKernel and sbin/update trust (Docs/Signing.md)"
		if [ "$QOS_RELEASE" != 1 ]; then
			"$QOSSIGN" public "$DEVELOPMENT_KEY" || exit 1
		fi
		if [ -f "$RELEASE_KEY" ]; then
			"$QOSSIGN" public "$RELEASE_KEY" || exit 1
		elif [ "$QOS_RELEASE" = 1 ]; then
			echo "error: a release image needs a release key: $QOSSIGN keygen release $RELEASE_KEY" >&2
			exit 1
		fi
	} > "$OUT/trusted_keys.prt"
}
NM=${NM:-nm}
CXXFILT=${CXXFILT:-c++filt}
INC="-iSrc/include/"
. tools/cxxflags.sh

# QOS_64=1: the 64-bit image (Docs/LongMode.md), Output/qos64.img, next to
# the 32-bit Output/qos.img. Its parts are built into Output/x86_64 ($OUT)
# under the same names as the 32-bit ones in Output.
QOS_64=${QOS_64:-0}
if [ "$QOS_64" = 1 ]; then
	IMAGE=Output/qos64.img
	OUT=Output/x86_64
	NASM_OBJECT=elf64
	NASM_DEFINES=-DQOS_64
	LD_EMULATION=elf_x86_64
	MODULE_FLAGS=$QOS_MODULE64_FLAGS
	MODULE_WIDTH=-m64
	QOS_ARCH=x86_64
	PICOLIBC_CODE="'-m64', '-march=x86-64'"
else
	IMAGE=Output/qos.img
	OUT=Output
	NASM_OBJECT=elf32
	NASM_DEFINES=
	LD_EMULATION=elf_i386
	MODULE_FLAGS=$QOS_MODULE_FLAGS
	MODULE_WIDTH=-m32
	QOS_ARCH=i686
	PICOLIBC_CODE="'-m32', '-march=i686', '-mpreferred-stack-boundary=2'"
fi
# QOS_CPU=e350: the programs and their libraries (picolibc, libposix, the
# runtime, lib/*.so, the ports) built for that processor only, the AMD
# E-350 (Bobcat: up to SSSE3 and SSE4a, POPCNT, LZCNT; -march=btver1), not
# for any x86 of the width. QKernel and the modules stay as they are (no
# SSE in ring 0). Into a directory and an image of their own, next to the
# width's (Output/x86_64-e350, Output/qos64-e350.img; Output/i686-e350,
# Output/qos-e350.img), made from the width's image the first time.
QOS_CPU=${QOS_CPU:-}
GENERIC_IMAGE=$IMAGE
case "$QOS_CPU" in
"") CPU_FLAGS= ;;
e350) CPU_FLAGS="-march=btver1 -mtune=btver1" ;;
*) echo "error: QOS_CPU=$QOS_CPU: known is e350" >&2; exit 1 ;;
esac
if [ -n "$QOS_CPU" ]; then
	OUT=Output/$QOS_ARCH-$QOS_CPU
	IMAGE=${IMAGE%.img}-$QOS_CPU.img
	PICOLIBC_CODE=$(echo "$PICOLIBC_CODE" | sed "s/'-march=[a-z0-9-]*'/'-march=btver1', '-mtune=btver1'/")
fi
export QOS_CPU
# its test disk (tools/make_test_disk.sh): Output/test.img, test64.img,
# test64-e350.img
TEST_DISK=Output/test${IMAGE#Output/qos}
mkdir -p "$OUT/obj"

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
	record_compile_with "$CXX" "$@"
}

# record_compile_with COMPILER SOURCE OBJECT FLAGS...: the same with another compiler
record_compile_with() {
	compiler=$1; src=$2; obj=$3; shift 3
	grep -qF "\"file\": \"$ROOT/$src\"" "$COMPILE_DB" && return 0
	# shellcheck disable=SC2116,SC2086
	printf '  {"directory": "%s", "file": "%s", "output": "%s", "command": "%s"},\n' \
		"$ROOT" "$ROOT/$src" "$ROOT/$obj" "$(echo $compiler "$@" -c "$src" -o "$obj")" >> "$COMPILE_DB"
}

# The headers in Src/cpp/include/qos/ are divided by who may use them:
#   qos/          the basics
#   qos/abi/      contracts between two sides
#   qos/storage/  disks and file systems (stage 2 and modules)
#   qos/boot/     stage 2 only
#   qos/kernel/   QKernel only
#   qos/runtime/     user programs only
#   qos/modules/  the modules' interfaces, plain C++ (modules and programs):
#                 of qos/ only each other (sockets.h, what several share)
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
	check_includes Src/user -- kernel/ boot/ storage/ net/
	check_includes Src/cpp/kernel -- runtime/ boot/ net/
	check_includes Src/cpp/stage2 -- kernel/ runtime/ net/
	check_includes Src/cpp/common Src/cpp/module Src/modules -- kernel/ runtime/ boot/
	check_includes $QOS_INCLUDE/*.h $QOS_INCLUDE/abi $QOS_INCLUDE/storage $QOS_INCLUDE/net -- kernel/ runtime/ boot/
	check_includes $QOS_INCLUDE/kernel -- runtime/ boot/
	check_includes $QOS_INCLUDE/runtime -- kernel/ boot/ storage/
	found=$(grep -rnE '#include "qos/' $QOS_INCLUDE/modules | grep -vE '#include "qos/modules/' || true)
	if [ -n "$found" ]; then
		echo "error: layering: the modules' interfaces may only include each other of qos/:" >&2
		echo "$found" >&2
		exit 1
	fi
}

# objects_of NAME SOURCE...: "FILE OBJECT" per line for the .cpp files of
# the SOURCEs, in the order a shell glob gives (C collation). A directory:
# its files and its subdirectories' files, each object at the same path
# under Output/obj/NAME/ as the file under the directory (memory/paging.cpp:
# memory/paging.o, that directory made); a .cpp file: by its own name.
objects_of() {
	objects_part=$1; shift
	for objects_source in "$@"; do
		if [ -d "$objects_source" ]; then
			find "$objects_source" -name '*.cpp' | LC_ALL=C sort | while read -r objects_src; do
				objects_relative=${objects_src#"$objects_source"/}
				case $objects_relative in */*) mkdir -p "$OUT/obj/$objects_part/${objects_relative%/*}" ;; esac
				echo "$objects_src $OUT/obj/$objects_part/${objects_relative%.cpp}.o"
			done
		else
			echo "$objects_source $OUT/obj/$objects_part/$(basename "${objects_source%.cpp}").o"
		fi
	done
}

# link_program NAME ENTRY.asm|- SCRIPT.ld SOURCE...
# Compiles every .cpp in the source dirs and their subdirectories (or a
# SOURCE that is a .cpp file) to Output/obj/NAME/ (objects_of), assembles
# the entry code (none with -), links with the script and writes Output/NAME.elf,
# .map (link map), .lst (disassembly), .gc (sections --gc-sections
# removed because nothing uses them) and .prt (flat binary). Only the
# objects built now are linked, so stale objects are harmless. Extra ld
# arguments (libraries, options) can be passed in LINK_EXTRA, extra
# compiler arguments in COMPILE_EXTRA, other compiler flags than
# $QOS_FLAGS in COMPILE_FLAGS, 64-bit objects with NASM_FORMAT=elf64,
# LD_EMULATION=elf_x86_64 (NASM_DEFINES: -D options for the entry code).
# compile_side_by_side COMPILER LIST FLAGS...: compile the SOURCE OBJECT
# lines of LIST with COMPILER and FLAGS, as many at once as there are
# processors; only what is out of date (is_object_stale), all of them when
# the compiler or flags differ from the last time (LIST.flags)
compile_side_by_side() {
	compiler=$1; list=$2; shift 2
	[ -s "$list" ] || return 0
	flags="$compiler $*"
	case $compiler in	# QOS's compiler: its options in the specs file count too
	"$ROOT/$OUT/toolchain/"*) flags="$flags $(cksum < "$OUT/toolchain/qos.specs")" ;;
	esac
	if [ "$(cat "$list.flags" 2>/dev/null)" = "$flags" ]; then
		while read -r src obj; do
			if is_object_stale "$src" "$obj"; then echo "$src $obj"; fi
		done < "$list" > "$list.stale"
	else
		cp "$list" "$list.stale"
		rm -f "$list.flags"	# written again only once all of them compiled
	fi
	if [ -s "$list.stale" ]; then
		# -MD: OBJECT's .d, the files it was made of, for is_object_stale
		# shellcheck disable=SC2016
		COMPILER="$compiler" COMPILE_ARGUMENTS="$*" \
			xargs -P "$(nproc)" -n 2 sh -c '$COMPILER -c -MD $COMPILE_ARGUMENTS "$0" -o "$1"' < "$list.stale" || exit 1
	fi
	echo "$flags" > "$list.flags"
}

# is_object_stale SOURCE OBJECT: OBJECT, its .d or its .d's files (the
# source and every header) missing, or one of them newer than OBJECT
is_object_stale() {
	deps="${2%.o}.d"
	[ -f "$2" ] && [ -f "$deps" ] && [ "$deps" -nt "$1" ] || return 0
	# shellcheck disable=SC2046
	[ -n "$(find $(sed 's/^[^:]*://; s/\\$//' "$deps") -newer "$2" -print -quit 2>&1)" ]
}

link_program() {
	name=$1; entry=$2; script=$3; shift 3
	mkdir -p "$OUT/obj/$name"
	objs=""
	if [ "$entry" != "-" ]; then
		objs="$OUT/obj/$name/entry.o"
		$NASM -f "$NASM_OBJECT" $NASM_DEFINES $INC "$entry" -o "$OUT/obj/$name/entry.o"
	fi
	compiles="$OUT/obj/$name/compiles"	# SOURCE OBJECT per line, compiled side by side
	objects_of "$name" "$@" > "$compiles"
	while read -r src obj; do
		# shellcheck disable=SC2086
		record_compile "$src" "$obj" ${COMPILE_FLAGS:-$QOS_FLAGS} $COMPILE_EXTRA $CXXFLAGS
		objs="$objs $obj"
	done < "$compiles"
	# shellcheck disable=SC2086
	compile_side_by_side "$CXX" "$compiles" ${COMPILE_FLAGS:-$QOS_FLAGS} $COMPILE_EXTRA $CXXFLAGS
	# shellcheck disable=SC2086
	$LD -m "$LD_EMULATION" -T "$script" -Map "$OUT/$name.map" \
		--gc-sections --print-gc-sections -o "$OUT/$name.elf" $objs $LINK_EXTRA 2> "$OUT/$name.gc" ||
		{ cat "$OUT/$name.gc" >&2; exit 1; }
	$OBJCOPY -O binary "$OUT/$name.elf" "$OUT/$name.prt"
	$OBJDUMP -d -M intel -C "$OUT/$name.elf" > "$OUT/$name.lst"
}

# import_library NAME OBJECT...
# Writes the import library Output/libNAME.so (soname NAME) of the exports
# in the objects (a module's, or QKernel's: its own modules), which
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
	mkdir -p "$OUT/obj/$name"
	# shellcheck disable=SC2086
	wanted=$($NM --defined-only $objs | awk '{print $3}' | grep '^_ZN3qos10module_api6detail8FunctionI' |
		$CXXFILT | sed -n 's/^qos::module_api::detail::Function<&\([^,]*\), [^(]*(\*)(\(.*\))>::invoke(.*$/\1(\2)/p' |
		grep "^$name::" | sort -u)
	# the defined functions, mangled and demangled side by side (one c++filt for all)
	# shellcheck disable=SC2086
	$NM --defined-only $objs | awk '$2 == "T" {print $3}' | sort -u > "$OUT/obj/$name/defined"
	$CXXFILT < "$OUT/obj/$name/defined" | paste "$OUT/obj/$name/defined" - > "$OUT/obj/$name/defined.demangled"
	echo "$wanted" > "$OUT/obj/$name/wanted"
	exports=$(awk -F '\t' 'NR == FNR { wanted[$0] = 1; next } $2 in wanted { print $1 }' \
		"$OUT/obj/$name/wanted" "$OUT/obj/$name/defined.demangled")
	: > "$OUT/obj/$name/imports.asm"
	for symbol in $exports; do
		printf 'global %s:function\n%s:\n\tud2\n' "$symbol" "$symbol" >> "$OUT/obj/$name/imports.asm"
	done
	exports=$(echo $exports)
	if [ "$(echo "$wanted" | grep -c .)" != "$(echo $exports | wc -w)" ]; then
		echo "error: $name exports functions it doesn't define:" >&2
		echo "$wanted" >&2
		exit 1
	fi
	$NASM -f "$NASM_OBJECT" "$OUT/obj/$name/imports.asm" -o "$OUT/obj/$name/imports.o"
	$LD -m "$LD_EMULATION" -shared -soname "$name" -o "$OUT/lib$name.so" "$OUT/obj/$name/imports.o"
	# by its soname too, for linking a program whose libraries import it
	mkdir -p $OUT/imports
	ln -sf "../lib$name.so" "$OUT/imports/$name"
	echo "  $name exports: $exports"
}

# link_module NAME SOURCE...
# A ring 0 module: every .cpp in the source dirs (or a SOURCE that is a
# .cpp file), plus its own copy of
# memcpy/memcmp/... (Src/cpp/common/memory.cpp: g++ and the standard
# headers call them, e.g. std::string_view's ==), strlen (string.cpp), of
# std::terminate / __cxa_pure_virtual (cxxabi.cpp: e.g. string_view::substr's
# range check), of qos::SpinLock (spinlock.cpp; ld drops it where unused)
# and the module runtime (Src/cpp/module: operator new and delete on the
# kernel heap, the std::__throw_* functions), compiled hosted
# (QOS_MODULE_FLAGS: std::string, std::vector; picolibc's headers, so
# picolibc is built first) and position-independent (-fPIE), and linked as
# a self-contained PIE (no libraries but the import libraries of memory and
# debug, which the runtime uses, and GCC's libstdc++.a; entry qos_module), stored as
# Output/NAME.prt (store_elf). QKernel's loader
# (qos::module) relocates it. A module that uses another module's exports
# is linked against that module's import library (LINK_EXTRA, with -z now);
# the loader binds those imports straight to the exported functions.
#
# Also writes the module's import library (import_library above).
# driver_words WORD...: ld's options for the compiler driver: "-z X" as
# -Wl,-z,X, "--x" as -Wl,--x; files and the rest as they are
driver_words() {
	words=""
	while [ $# -gt 0 ]; do
		case $1 in
		-z) words="$words -Wl,-z,$2"; shift ;;
		--*) words="$words -Wl,$1" ;;
		*) words="$words $1" ;;
		esac
		shift
	done
	echo "$words"
}

# GCC's own 32-bit libstdc++.a, last in a module's link: ld takes from it only
# the objects a module needs, the parts of the containers the headers leave
# out (std::map's and std::set's _Rb_tree_insert_and_rebalance, tree.o:
# position-independent, needing nothing of glibc's). Whatever the module
# runtime defines (operator new and delete, the std::__throw_* functions)
# comes from there. Some of the archive uses SSE or the x87 (std::list's
# list.o; std::unordered_map, whose load factor is a float), which ring 0
# must never run (SSE is off, and a module call doesn't save the program's
# FPU state): link_module refuses a module with any such instruction.
MODULE_LIBSTDCXX=$($CXX $MODULE_WIDTH -print-file-name=libstdc++.a)

# has_floating_point NAME: whether $OUT/NAME.lst has an SSE or x87
# instruction (the registers xmm0-15 or st(i), or an x87 mnemonic, after the tab
# objdump puts before it: an address or operand can read "fadd" too)
has_floating_point() {
	grep -qP '\b(xmm([0-9]|1[0-5])\b|st\([0-7]\))|\tf(ld|ild|st|stp|istp|isttp|mul|div|divr|add|sub|subr|cos|sin|sqrt|xch|ucom|ucomi|ucomip|com|comp|ldz|ld1|chs|abs|nstcw|ldcw|wait|nclex|xsave|xrstor)\b' "$OUT/$1.lst"
}

link_module() {
	name=$1; shift
	mkdir -p "$OUT/obj/$name"
	objs=""
	build_picolibc	# its headers
	compiles="$OUT/obj/$name/compiles"	# SOURCE OBJECT per line, compiled side by side
	objects_of "$name" "$@" Src/cpp/common/memory.cpp Src/cpp/common/string.cpp Src/cpp/common/cxxabi.cpp \
		Src/cpp/common/spinlock.cpp Src/cpp/module > "$compiles"
	# the module's own headers by their path from its folder ("tcp/tcp_table.h")
	module_include="-iquote $ROOT/Src/modules/$name"
	while read -r src obj; do
		# shellcheck disable=SC2086
		record_compile "$src" "$obj" $MODULE_FLAGS $module_include -fPIE $CXXFLAGS
		objs="$objs $obj"
	done < "$compiles"
	# shellcheck disable=SC2086
	compile_side_by_side "$CXX" "$compiles" $MODULE_FLAGS $module_include -fPIE $CXXFLAGS
	# through the compiler driver, for the link-time optimisation (-flto in
	# QOS_MODULE_FLAGS: the driver runs GCC's plugin); ld's own options as -Wl,
	# shellcheck disable=SC2086
	$CXX $MODULE_FLAGS -fPIE $CXXFLAGS -nostdlib -pie -Wl,--no-dynamic-linker -Wl,--build-id=none \
		-Wl,-z,separate-code -Wl,-z,noexecstack -Wl,-e,qos_module -Wl,-Map,"$OUT/$name.map" \
		-Wl,--gc-sections -Wl,--print-gc-sections -o "$OUT/$name.elf" $objs $(driver_words $LINK_EXTRA) \
		$OUT/libmemory.so $OUT/libdebug.so "$MODULE_LIBSTDCXX" 2> "$OUT/$name.gc" ||
		{ cat "$OUT/$name.gc" >&2; exit 1; }
	$OBJDUMP -d -M intel -C "$OUT/$name.elf" > "$OUT/$name.lst"
	if has_floating_point "$name"; then
		echo "error: module $name uses floating point or SSE ($OUT/$name.lst), which ring 0 can't" >&2
		exit 1
	fi
	store_elf "$name"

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
# (KERNEL_MODULES) from its objects
build_kernel() {
	if [ "$QOS_64" = 1 ]; then
		$NASM $INC $NASM_DEFINES Src/Root/ap_start.asm -o "$OUT/ap_start.bin"	# embedded by qkernel.asm
		# QKernel runs in the top 2GB (qkernel.ld, Docs/KernelAddressSpace.md)
		COMPILE_FLAGS="$QOS_KERNEL64_FLAGS" LINK_EXTRA="--defsym=KERNEL_BASE=0xFFFFFFFF80000000" \
			link_program qkernel Src/Root/qkernel.asm Src/Root/qkernel.ld Src/cpp/common Src/cpp/kernel Src/cpp/signing
		awk '/^[0-9a-f]+ </ { in_fpu = /<qos::fpu::/ } !in_fpu' "$OUT/qkernel.lst" > "$OUT/qkernel_rest.lst"
		if has_floating_point qkernel_rest; then
			echo "error: QKernel uses floating point or SSE outside qos::fpu ($OUT/qkernel_rest.lst)" >&2
			exit 1
		fi
		kernel_objs=$objs
		for kernel_module in $KERNEL_MODULES; do
			# shellcheck disable=SC2086
			import_library "$kernel_module" $kernel_objs
		done
		return
	fi
	$NASM $INC Src/Root/ap_start.asm -o Output/ap_start.bin	# embedded by qkernel.asm
	LINK_EXTRA="--defsym=KERNEL_BASE=0" link_program qkernel Src/Root/qkernel.asm Src/Root/qkernel.ld Src/cpp/common Src/cpp/kernel Src/cpp/signing
	# the x87's and SSE's registers are the running program's: only qos::fpu,
	# which saves them, may touch them (a 64-bit atomic does: qos/kernel/atomic64.h)
	awk '/^[0-9a-f]+ </ { in_fpu = /<qos::fpu::/ } !in_fpu' Output/qkernel.lst > Output/qkernel_rest.lst
	if has_floating_point qkernel_rest; then
		echo "error: QKernel uses floating point or SSE outside qos::fpu (Output/qkernel_rest.lst)" >&2
		exit 1
	fi
	kernel_objs=$objs
	for kernel_module in $KERNEL_MODULES; do
		# shellcheck disable=SC2086
		import_library "$kernel_module" $kernel_objs
	done
}
KERNEL_MODULES="events debug programs modules acpi memory uptime cpus randomness keyboard threads interrupts"

# For a module that reads a file in etc/ (qos/config_file.h): it imports fs and debug
CONFIG_FILE="Src/cpp/config/config_file.cpp Src/cpp/config/config_reader.cpp"

# For a module that calls netstack's tcp_accept, tcp_connect, tcp_send or tcp_receive
NETSTACK_CALLS="Src/cpp/interfaces/netstack.cpp"

# ata's reader of partition tables, for fs too (disks that aren't ata's)
PARTITION_TABLE="Src/modules/ata/partition_table.cpp Src/modules/ata/mbr.cpp Src/modules/ata/gpt.cpp Src/modules/ata/crc32.cpp"

# The modules (Src/modules/NAME, file mods/NAME), in build order: a module
# after those whose import libraries it links against. To add one: a case
# in build_module and its name here.
MODULES="serial pci ata nvme fs channels userenv netdev e1000 r8169 rtl8139 bce netstack netsockets netterm thermal probe perf usb g19 display radeon bochsvga hotkeys hdaudio startup"
# Of those, the ones a machine only has when their device is in it: packages
# of their own (tools/pkg_stage_drivers.sh, Docs/HardwareSupport.md)
DRIVERS="nvme e1000 r8169 rtl8139 bce usb g19 radeon bochsvga hdaudio thermal perf"
# Of those, the network drivers: not packages, since a machine without its own
# can't fetch any. All are kept in lib/ (net-NAME), the enabled ones also in
# mods/ (sbin/netmod).
NETWORK_DRIVERS="e1000 r8169 rtl8139 bce"
# Modules only for the test programs (hello and perftest call testmod): not
# in the images, tools/make_test_disk.sh puts them on the test disk
TEST_MODULES="testmod"
# put_module_files IMAGE NAME: what module NAME reads, besides itself
put_module_files() {
	case $2 in
	bce) qosfs_run "$1" put -c 1 --grow "$OUT/bce.fw" lib/bce.fw ;;
	esac
	case " $NETWORK_DRIVERS " in
	*" $2 "*) image_put "$1" "lib/net-$2" "$2" -c 1 --grow ;;
	esac
	case " $DRIVERS " in
	*" $2 "*) [ "$QOS_64" = 1 ] || return 0
		# shellcheck disable=SC2046
		python3 -I tools/driver_list.py "$OUT/drivers" $(for driver in $DRIVERS; do echo "$OUT/$driver.prt"; done)
		qosfs_run "$1" put -c 1 --grow "$OUT/drivers" lib/drivers ;;
	esac
}
build_module() {
	imports="-z now --hash-style=sysv --as-needed"
	case $1 in
	testmod) link_module testmod Src/modules/testmod ;;
	serial) link_module serial Src/modules/serial ;;
	ata) LINK_EXTRA="$imports $OUT/libevents.so $OUT/libpci.so $OUT/libuptime.so $OUT/libprograms.so $OUT/librandomness.so" \
		link_module ata Src/modules/ata Src/cpp/common/text_line.cpp Src/cpp/common/guid.cpp ;;
	nvme) LINK_EXTRA="$imports $OUT/libata.so $OUT/libpci.so $OUT/libuptime.so $OUT/libdebug.so" \
		link_module nvme Src/modules/nvme Src/cpp/common/text_line.cpp ;;
	fs) LINK_EXTRA="$imports $OUT/libata.so $OUT/libevents.so $OUT/libdebug.so $OUT/libprograms.so $OUT/librandomness.so $OUT/libuptime.so $OUT/libthreads.so" \
		link_module fs Src/modules/fs $PARTITION_TABLE $CONFIG_FILE Src/cpp/common/qos_fs.cpp Src/cpp/common/text_line.cpp Src/cpp/common/guid.cpp Src/cpp/common/cpuid.cpp ;;
	channels) LINK_EXTRA="$imports $OUT/libkeyboard.so $OUT/libfs.so $OUT/libevents.so $OUT/libthreads.so $OUT/libdebug.so $OUT/libprograms.so $OUT/libuptime.so" \
		link_module channels Src/modules/channels ;;
	userenv) LINK_EXTRA="$imports $OUT/libevents.so $OUT/libprograms.so $OUT/libfs.so" link_module userenv Src/modules/userenv ;;
	pci) link_module pci Src/modules/pci ;;
	netdev) link_module netdev Src/modules/netdev ;;
	e1000) LINK_EXTRA="$imports $OUT/libpci.so $OUT/libnetdev.so $OUT/libinterrupts.so" link_module e1000 Src/modules/e1000 ;;
	r8169) LINK_EXTRA="$imports $OUT/libpci.so $OUT/libnetdev.so $OUT/libuptime.so $OUT/libinterrupts.so" link_module r8169 Src/modules/r8169 ;;
	rtl8139) LINK_EXTRA="$imports $OUT/libpci.so $OUT/libnetdev.so $OUT/libuptime.so" link_module rtl8139 Src/modules/rtl8139 ;;
	bce) LINK_EXTRA="$imports $OUT/libpci.so $OUT/libnetdev.so $OUT/libuptime.so $OUT/libfs.so $OUT/libinterrupts.so" \
		link_module bce Src/modules/bce Src/cpp/common/text_line.cpp
		# its firmware, from the third-party header (Docs/Bce.md)
		if [ ! -f "$OUT/bce.fw" ] || [ third_party/bce/if_bcefw.h -nt "$OUT/bce.fw" ] || [ tools/bce_firmware.py -nt "$OUT/bce.fw" ]; then
			python3 -I tools/bce_firmware.py third_party/bce/if_bcefw.h "$OUT/bce.fw"
		fi ;;
	netstack) LINK_EXTRA="$imports $OUT/libnetdev.so $OUT/libuptime.so $OUT/libfs.so $OUT/libevents.so $OUT/libprograms.so $OUT/librandomness.so $OUT/libthreads.so" \
		link_module netstack Src/modules/netstack $CONFIG_FILE ;;
	netsockets) LINK_EXTRA="$imports $OUT/libnetstack.so $OUT/libfs.so $OUT/libchannels.so $OUT/libevents.so $OUT/libprograms.so $OUT/libthreads.so $OUT/libuptime.so" \
		link_module netsockets Src/modules/netsockets $NETSTACK_CALLS ;;
	netterm) LINK_EXTRA="$imports $OUT/libchannels.so $OUT/libnetstack.so" link_module netterm Src/modules/netterm $NETSTACK_CALLS ;;
	thermal) LINK_EXTRA="$imports $OUT/libpci.so" link_module thermal Src/modules/thermal Src/cpp/common/text_line.cpp ;;
	probe) LINK_EXTRA="$imports $OUT/libata.so $OUT/libacpi.so $OUT/libfs.so" link_module probe Src/modules/probe ;;
	perf) LINK_EXTRA="$imports $OUT/libcpus.so $OUT/libdebug.so $OUT/libevents.so $OUT/libprograms.so" link_module perf Src/modules/perf Src/cpp/common/text_line.cpp ;;
	hdaudio) LINK_EXTRA="$imports $OUT/libpci.so $OUT/libdebug.so $OUT/libuptime.so $OUT/libprograms.so $OUT/libdisplay.so $OUT/libhotkeys.so" link_module hdaudio Src/modules/hdaudio Src/cpp/common/text_line.cpp ;;
	display) LINK_EXTRA="$imports $OUT/libchannels.so $OUT/libfs.so $OUT/libprograms.so $OUT/libuptime.so" link_module display Src/modules/display ;;
	bochsvga) LINK_EXTRA="$imports $OUT/libpci.so $OUT/libchannels.so $OUT/libdisplay.so" link_module bochsvga Src/modules/bochsvga ;;
	radeon) LINK_EXTRA="$imports $OUT/libpci.so $OUT/libdebug.so $OUT/libuptime.so $OUT/libchannels.so $OUT/libdisplay.so" link_module radeon Src/modules/radeon Src/cpp/common/text_line.cpp ;;
	usb) LINK_EXTRA="$imports $OUT/libfs.so $OUT/libpci.so $OUT/libuptime.so $OUT/libkeyboard.so $OUT/libdebug.so" \
		link_module usb Src/modules/usb Src/cpp/common/text_line.cpp ;;
	g19) LINK_EXTRA="$imports $OUT/libusb.so $OUT/libfs.so $OUT/libdebug.so $OUT/libevents.so" \
		link_module g19 Src/modules/g19 ;;
	hotkeys) LINK_EXTRA="$imports $OUT/libkeyboard.so $OUT/libevents.so $OUT/libfs.so $OUT/libuptime.so $OUT/libdebug.so $OUT/libchannels.so" \
		link_module hotkeys Src/modules/hotkeys $CONFIG_FILE Src/cpp/common/text_line.cpp ;;
	startup) LINK_EXTRA="$imports $OUT/libprograms.so $OUT/libuserenv.so $OUT/libchannels.so $OUT/libcpus.so $OUT/libfs.so $OUT/libdisplay.so $OUT/libdebug.so" link_module startup Src/modules/startup $CONFIG_FILE ;;
	*) echo "error: no module $1 (add it to build_module and MODULES in tools/build_lib.sh)" >&2; exit 1 ;;
	esac
}

# Programs are compiled hosted with QOS's own compilers (make_toolchain
# below: i686-qos-g++, tools/make_toolchain.sh; why each flag:
# tools/cxxflags.sh) against picolibc as their C library (build_picolibc below: the sysroot
# Output/picolibc), with Src/user/runtime/include, Src/user/compat/*/include and
# third_party/libstdc++ ahead
# of gcc's C++ headers (QOS's <filesystem>, libstdc++'s target headers for
# picolibc instead of glibc), and built with CMake (build_program below,
# cmake/qos-toolchain.cmake): linked with the runtime (crt0, operator
# new, the std::__throw_* functions, streams), libposix (the POSIX calls
# under picolibc), picolibc's libc.a, the import libraries of the modules
# and libgcc (64-bit division, which -nostdlib leaves out): dynamic
# executables (PT_DYNAMIC), no interpreter, every import bound at load (-z
# now), DT_NEEDED only for the modules a program uses (--as-needed). The
# libraries are made here.
AR=${AR:-ar}

# build_picolibc: picolibc (third_party/picolibc), the C library of
# programs, built with its own build system, Meson (MESON=..., else
# meson, else uvx meson), in Output/picolibc-build and installed as the
# sysroot of programs: Output/picolibc/usr/include and usr/lib/libc.a.
# Only when it is missing, older than its sources or built with other
# options (Output/picolibc-options) (it takes a minute). fast-bufio: an
# fwrite or fread as big as the buffer goes straight to write/read;
# fstat-bufsiz: a stream's buffer is st_blksize big (libposix: 16KB for
# files, as each fs::write costs disk flushes, whatever its size).
# mb-capable: UTF-8 (setlocale(LC_ALL, ""); without it C, ASCII only).
# Threads: its locks (malloc's, atexit's, each FILE's) and errno, a
# function (*__qos_errno()), are libposix's (libc_locks.cpp).
# The cross file is made here, for this run's compiler, with the code
# generation flags of programs (tools/cxxflags.sh) that apply to C.
PICOLIBC_OPTIONS="-Dmultilib=false -Dtests=false -Dpicocrt=false -Dsemihost=false -Dspecsdir=none
	-Dos-fallback=true -Dlibdl=false -Dbuildtype=minsize -Ddebug=false
	-Dsingle-thread=false -Dstdio-locking=true -Dthread-local-storage=false -Derrno-function=__qos_errno
	-Dposix-console=false -Dstdio-exit-flush=true -Dio-long-long=true -Dfast-bufio=true -Dfstat-bufsiz=true
	-Dmb-capable=true"
# find_meson: MESON as given, else meson, else uvx meson
find_meson() {
	[ -n "$MESON" ] && return
	if command -v meson > /dev/null; then
		MESON=meson
	elif command -v uvx > /dev/null; then
		MESON="uvx meson"
	else
		echo "error: picolibc needs Meson (MESON=path, or install meson or uv)" >&2
		exit 1
	fi
}
build_picolibc() {
	if [ -f $OUT/picolibc/usr/lib/libc.a ] && [ -z "$(find third_party/picolibc \
		-newer $OUT/picolibc/usr/lib/libc.a -print -quit)" ] \
		&& [ "$(cat $OUT/picolibc-options 2> /dev/null)" = "$PICOLIBC_OPTIONS" ]; then
		return
	fi
	echo "picolibc ($OUT/picolibc)"
	find_meson
	mkdir -p Output
	cat > $OUT/picolibc-cross.txt <<CROSS
[binaries]
c = ['${CXX%g++}gcc', $PICOLIBC_CODE, '-fno-asynchronous-unwind-tables',
	'-fno-pic', '-fstack-protector-strong', '-mstack-protector-guard=global', '-fcf-protection=none', '-fno-ident', '--param=min-pagesize=0', '-nostdlib']
ar = '$AR'
strip = 'strip'

[host_machine]
system = 'none'
cpu_family = '$([ "$QOS_ARCH" = x86_64 ] && echo x86_64 || echo x86)'
cpu = '$QOS_ARCH'
endian = 'little'

[properties]
skip_sanity_check = true
CROSS
	picolibc_wipe=""
	[ -d $OUT/picolibc-build/meson-private ] && picolibc_wipe=--wipe	# configured before: anew
	# shellcheck disable=SC2086
	{ $MESON setup $picolibc_wipe $OUT/picolibc-build third_party/picolibc --cross-file $OUT/picolibc-cross.txt \
		--prefix "$ROOT/$OUT/picolibc/usr" $PICOLIBC_OPTIONS \
		&& $MESON compile -C $OUT/picolibc-build && $MESON install -C $OUT/picolibc-build; } \
		> $OUT/picolibc.log 2>&1 || { tail -30 $OUT/picolibc.log >&2; exit 1; }
	touch $OUT/picolibc/usr/lib/libc.a	# newer than its sources (install keeps the times)
	printf '%s' "$PICOLIBC_OPTIONS" > $OUT/picolibc-options
}

# build_picolibc_pic: in the 64-bit build, picolibc once more as
# position-independent code (-fPIC), for bin/linux, which runs far above
# 4GB (Docs/KernelAddressSpace.md, "bin/linux's own layout"): only its
# libc.a, in Output/x86_64/picolibc-pic-build (the headers are the
# sysroot's). When missing, older than its sources or built with other
# options, as build_picolibc.
build_picolibc_pic() {
	pic_build=$OUT/picolibc-pic-build
	if [ -f $pic_build/libc.a ] && [ -z "$(find third_party/picolibc -newer $pic_build/libc.a -print -quit)" ] \
		&& [ "$(cat $OUT/picolibc-pic-options 2> /dev/null)" = "$PICOLIBC_OPTIONS" ]; then
		return
	fi
	echo "picolibc, position-independent ($pic_build)"
	find_meson
	sed "s/'-fno-pic'/'-fPIC'/" $OUT/picolibc-cross.txt > $OUT/picolibc-pic-cross.txt
	picolibc_wipe=""
	[ -d $pic_build/meson-private ] && picolibc_wipe=--wipe
	# shellcheck disable=SC2086
	{ $MESON setup $picolibc_wipe $pic_build third_party/picolibc --cross-file $OUT/picolibc-pic-cross.txt \
		--prefix "$ROOT/$pic_build/install" $PICOLIBC_OPTIONS && $MESON compile -C $pic_build; } \
		> $OUT/picolibc-pic.log 2>&1 || { tail -30 $OUT/picolibc-pic.log >&2; exit 1; }
	touch $pic_build/libc.a
	printf '%s' "$PICOLIBC_OPTIONS" > $OUT/picolibc-pic-options
}

# build_pic_libraries: in the 64-bit build, the libraries of programs as
# position-independent code for bin/linux (linked at 0x7F0000000000, far
# from the Linux program's addresses): picolibc (build_picolibc_pic),
# Output/x86_64/libposix_pic.a, libqosrt_pic.a and libpthread_pic.a, and
# Output/x86_64/linux-libraries.ld, which names them as the toolchain's
# lib/libc.so names the others (bin/linux links it with -nodefaultlibs:
# Src/user/linux/CMakeLists.txt). Compiled again only what changed.
build_pic_libraries() {
	[ "$QOS_ARCH" = x86_64 ] || return 0
	build_picolibc_pic
	saved_cxxflags=$CXXFLAGS; saved_musl_flags=$MUSL_FLAGS
	CXXFLAGS="$saved_cxxflags -fPIC -iquote $ROOT/Src/user/compat/posix"; MUSL_FLAGS="$saved_musl_flags -fPIC"
	static_library posix_pic Src/user/compat/posix third_party/musl/src/network/*.c
	CXXFLAGS="$saved_cxxflags -fPIC"
	static_library qosrt_pic Src/user/runtime Src/cpp/interfaces/netsockets.cpp Src/cpp/interfaces/fs.cpp
	static_library pthread_pic Src/user/compat/pthread
	CXXFLAGS=$saved_cxxflags; MUSL_FLAGS=$saved_musl_flags
	sed "s|/libqosrt.a|/libqosrt_pic.a|; s|/libposix.a|/libposix_pic.a|; s|/picolibc/usr/lib/libc.a|/picolibc-pic-build/libc.a $ROOT/$OUT/libpthread_pic.a|; s|made by tools/make_toolchain.sh|position-independent, for bin/linux: made by build_pic_libraries (tools/build_lib.sh)|" \
		$OUT/toolchain/lib/libc.so > $OUT/linux-libraries.ld.new
	cmp -s $OUT/linux-libraries.ld.new $OUT/linux-libraries.ld || mv $OUT/linux-libraries.ld.new $OUT/linux-libraries.ld
	[ -f $OUT/linux-libraries.ld.new ] && rm $OUT/linux-libraries.ld.new
	return 0
}

# build_program_libraries: picolibc (build_picolibc), then the static
# libraries of programs, made from their own objects in Output/obj/posix
# and Output/obj/qosrt:
#   Output/libposix.a  the POSIX calls picolibc is built on (Src/user/compat/posix:
#                      open, read, write, sbrk, _exit, ...), with musl's DNS
#                      resolver for getaddrinfo (third_party/musl/src/network)
#   Output/libqosrt.a  the runtime (Src/user/runtime: crt0 with _start,
#                      operator new, streams, ...), with the caller's side
#                      of a module's interface (Src/cpp/interfaces/netsockets.cpp)
#   Output/libssp_nonshared.a the stack protector's __stack_chk_fail_local,
#                      linked into every shared library (Src/user/compat/ssp)
#   Output/libpthread.a POSIX threads (Src/user/compat/pthread), a library
#                      of its own: only programs that start threads link it
#                      (-lpthread, -pthread, CMake's Threads::Threads)
# Rebuilt when missing or older than a source, a header they could use or
# picolibc, and when POSIX_LIBRARY_REBUILD is set (compile.sh: once per
# run, so their files are in compile_commands.json).
build_program_libraries() {
	build_picolibc
	make_toolchain
	build_pic_libraries
	if [ -z "$POSIX_LIBRARY_REBUILD" ] && [ -f $OUT/libposix.a ] && [ -f $OUT/libqosrt.a ] \
		&& [ -z "$(find Src/user/compat Src/user/runtime Src/cpp/include \
		third_party/libstdc++ third_party/musl $OUT/picolibc/usr/lib/libc.a $OUT/toolchain/qos.specs \
		-newer $OUT/libposix.a -print -quit)" ] \
		&& [ -z "$(find Src/user/compat Src/user/runtime Src/cpp/include Src/cpp/interfaces/netsockets.cpp Src/cpp/interfaces/fs.cpp \
		third_party/libstdc++ $OUT/picolibc/usr/lib/libc.a $OUT/toolchain/qos.specs \
		-newer $OUT/libqosrt.a -print -quit)" ] && [ -f $OUT/libpthread.a ] \
		&& [ -z "$(find Src/user/compat Src/cpp/include $OUT/picolibc/usr/lib/libc.a $OUT/toolchain/qos.specs \
		-newer $OUT/libpthread.a -print -quit)" ] && [ -f $OUT/libssp_nonshared.a ] \
		&& [ -z "$(find Src/user/compat/ssp $OUT/toolchain/qos.specs -newer $OUT/libssp_nonshared.a -print -quit)" ]; then
		return
	fi
	# its own headers by their path from its folder ("files/paths.h")
	CXXFLAGS="$CXXFLAGS -iquote $ROOT/Src/user/compat/posix" static_library posix Src/user/compat/posix third_party/musl/src/network/*.c
	static_library qosrt Src/user/runtime Src/cpp/interfaces/netsockets.cpp Src/cpp/interfaces/fs.cpp
	static_library pthread Src/user/compat/pthread
	CXXFLAGS="$CXXFLAGS -fPIC" static_library ssp_nonshared Src/user/compat/ssp
	POSIX_LIBRARY_REBUILD=""
}

# make_toolchain: QOS's compilers for programs, Output/toolchain/bin/
# i686-qos-gcc and i686-qos-g++ (tools/make_toolchain.sh, with this run's
# $CXX), which build the programs' libraries and, through CMake, the
# programs; once per run
QOS_PROGRAM_CXX=$ROOT/$OUT/toolchain/bin/$QOS_ARCH-qos-g++
make_toolchain() {
	[ -n "$TOOLCHAIN_MADE" ] && return
	CXX=$CXX QOS_OUTPUT=$ROOT/$OUT QOS_ARCH=$QOS_ARCH QOS_CPU_FLAGS="$CPU_FLAGS" tools/make_toolchain.sh > /dev/null || exit 1
	TOOLCHAIN_MADE=1
}

# static_library NAME SOURCE...: Output/libNAME.a of the sources, compiled
# as program code (-Os, QOS_WARNINGS); a .c file is musl's (third_party/musl:
# C with its own glue header, MUSL_FLAGS)
QOS_PROGRAM_CC=$ROOT/$OUT/toolchain/bin/$QOS_ARCH-qos-gcc
MUSL_FLAGS="-std=gnu99 -D_GNU_SOURCE -include third_party/musl/qos/musl_qos.h -Ithird_party/musl/qos"
static_library() {
	library=$1; shift
	mkdir -p "$OUT/obj/$library"
	library_objs=""
	# SOURCE OBJECT per line, compiled side by side: musl's C, C++, start files
	c_compiles="$OUT/obj/$library/compiles.c"
	cxx_compiles="$OUT/obj/$library/compiles.cxx"
	start_compiles="$OUT/obj/$library/compiles.start"
	: > "$c_compiles"; : > "$cxx_compiles"; : > "$start_compiles"
	for source in "$@"; do
		if [ "${source%.c}" != "$source" ]; then
			obj="$OUT/obj/$library/$(basename "${source%.c}").o"
			echo "$source $obj" >> "$c_compiles"
			# shellcheck disable=SC2086
			record_compile_with "$QOS_PROGRAM_CC" "$source" "$obj" -Os $MUSL_FLAGS
			library_objs="$library_objs $obj"
			continue
		fi
		objects_of "$library" "$source" > "$OUT/obj/$library/objects"
		while read -r src obj; do
			# The start file (crt0) is no LTO object, as a C start file isn't: it
			# calls main as C does, with argc and argv, whether the program takes
			# them or not, which C++ code may not (and LTO would compare the two
			# forms of main)
			start_file=""
			# (and the stack protector's failure, called from code made after LTO)
			case "$(basename "$src")" in
			crt0.cpp | stack_protector.cpp) start_file="-fno-lto" ;;
			esac
			if [ -n "$start_file" ]; then
				echo "$src $obj" >> "$start_compiles"
			else
				echo "$src $obj" >> "$cxx_compiles"
			fi
			# shellcheck disable=SC2086
			record_compile_with "$QOS_PROGRAM_CXX" "$src" "$obj" -Os $QOS_WARNINGS $start_file $CXXFLAGS
			library_objs="$library_objs $obj"
		done < "$OUT/obj/$library/objects"
	done
	# shellcheck disable=SC2086
	compile_side_by_side "$QOS_PROGRAM_CC" "$c_compiles" -Os $MUSL_FLAGS
	# shellcheck disable=SC2086
	compile_side_by_side "$QOS_PROGRAM_CXX" "$cxx_compiles" -Os $QOS_WARNINGS $CXXFLAGS
	# shellcheck disable=SC2086
	compile_side_by_side "$QOS_PROGRAM_CXX" "$start_compiles" -Os $QOS_WARNINGS -fno-lto $CXXFLAGS
	# written again only when a member or the list of members changed, so
	# what links it isn't linked again for nothing
	# shellcheck disable=SC2086
	if [ -f "$OUT/lib$library.a" ] && [ "$(cat "$OUT/obj/$library/members" 2>/dev/null)" = "$library_objs" ] \
		&& [ -z "$(find $library_objs -newer "$OUT/lib$library.a" -print -quit)" ]; then
		return
	fi
	printf '!<arch>\n' > "$OUT/lib$library.a"	# an empty archive (no stale members)
	# shellcheck disable=SC2086
	$AR rcs "$OUT/lib$library.a" $library_objs
	echo "$library_objs" > "$OUT/obj/$library/members"
}

# configure_programs: the CMake build of the programs in Output/cmake
# (Src/user/CMakeLists.txt, cmake/qos-toolchain.cmake), configured once
# per run, with QOS's compilers (make_toolchain); CMake itself configures
# again when a CMakeLists.txt changed. A changed toolchain file or
# qos.specs makes it anew (CMake keeps the flags it was first configured
# with, and ninja doesn't see a change in the specs: everything is
# compiled again).
CMAKE=${CMAKE:-cmake}
configure_programs() {
	[ -n "$PROGRAMS_CONFIGURED" ] && return
	# The toolchain's flags only count in a new build (CMake caches them)
	make_toolchain
	if [ -f $OUT/cmake/CMakeCache.txt ] && { [ cmake/qos-toolchain.cmake -nt $OUT/cmake/CMakeCache.txt ] \
		|| [ $OUT/toolchain/qos.specs -nt $OUT/cmake/CMakeCache.txt ]; }; then
		[ -f $OUT/cmake/build.ninja ] && ninja -C $OUT/cmake -t clean > /dev/null 2>&1
		rm $OUT/cmake/CMakeCache.txt
	fi
	$CMAKE -S Src/user -B $OUT/cmake -G Ninja -DCMAKE_EXPORT_COMPILE_COMMANDS=ON -DQOS_OUTPUT="$ROOT/$OUT" \
		-DQOS_ARCH=$QOS_ARCH > $OUT/cmake.log 2>&1 ||
		{ cat $OUT/cmake.log >&2; exit 1; }
	PROGRAMS_CONFIGURED=1
}

# cmake_compile_commands: the compile commands of the CMake build
# (Output/cmake/compile_commands.json) added to COMPILE_DB, in its form
# (one entry per line would be nicer, but JSON is JSON: each entry gets
# its comma)
cmake_compile_commands() {
	sed '1d;$d' $OUT/cmake/compile_commands.json | sed '$ s/^}$/},/' >> "$COMPILE_DB"
}

# build_program NAME: the program in Src/user/NAME (its CMakeLists.txt),
# built with CMake in Output/cmake (header dependencies tracked there:
# only what changed is compiled again), then copied to Output/NAME.elf
# and .map, with the disassembly in .lst and the file for the disk in
# .prt (store_elf)
build_program() {
	build_program_libraries
	configure_programs
	$CMAKE --build $OUT/cmake --target "$1" -- --quiet || exit 1
	cp "$OUT/cmake/$1/$1" "$OUT/$1.elf"
	cp "$OUT/cmake/$1/$1.map" "$OUT/$1.map"
	$OBJDUMP -d -M intel -C "$OUT/$1.elf" > "$OUT/$1.lst"
	# the Linux program's AVX registers aren't kept at its system calls
	# (Docs/Avx.md): nothing in bin/linux may touch them
	if [ "$1" = linux ] && grep -qP '\tv[a-z0-9]+ .*[xyz]mm[0-9]' "$OUT/linux.lst"; then
		echo "error: bin/linux uses AVX ($OUT/linux.lst), which are the registers of the program it runs" >&2
		exit 1
	fi
	store_elf "$1"
}

# The programs (Src/user/NAME, file bin/NAME, executable) on the QOS
# volume, the one that is flashed. To add one: its name here, then
# ./build.sh NAME (QKernel reads programs from the disk through the module
# fs).
PROGRAMS="ls motd echo lsmod cat ln lsacpi lspci hardware ifconfig netdiag logger nettermd partitions probed tasklist ftasklist hashsum df sh sshd smartctl lscpu ntpdate linux smb wayland g19d fdisk mkfs sudo sudod sudokey mount umount update mkdir rmdir rm mv cp touch chmod reboot pkg kill useradd groupadd passwd login chown cores netmod"
# Programs for data/bin on the FAT32 data partition (in $PATH as bin is), not
# on the QOS volume: for what the system can do without.
# tools/make_test_disk.sh puts them there; onto a machine with
# tools/probe.py HOST --put Output/NAME.prt data/bin/NAME --executable.
DATA_PROGRAMS="audioctl videoctl photos pages jot perfstat dmesg installer signinfo temperature"
# Files the data programs read, FROM:PATH pairs (PATH on the data
# partition, as programs find it under data/): tools/make_test_disk.sh puts
# them there; onto a machine with tools/probe.py HOST --put FROM data/PATH.
DATA_SHARE="third_party/xkb/keymap.xkb:share/wayland/keymap.xkb"
# The test programs: built as the others, but never on the QOS volume:
# tools/make_test_disk.sh puts them into test/ on the FAT32 data partition
# of a test disk (Output/test.img), where programs find them as
# data/test/NAME. To add one: its name here, then ./build.sh NAME.
TEST_PROGRAMS="hello pathtest usertest bsptest frametest evtest fstest heaptest fattest stdiotest rlimtest tcptest socktest perftest yieldtest keytest jsontest exctest tracetest tmptest proctest duptest forktest spawntest copytest streamtest devtest ssltest runtest grouptest envtest primes udpsend udpecho dnstest threadtest gstest fputest pagestest pthreadtest tlstest cctest typing localsock waytest shmtest memfdtest unixtest manythreads highmemtest locktest fatbench disksum"
# The programs of PROGRAMS in sbin/, not bin/: the daemons,
# started at boot (mods/startup), ntpdate (setting the clock needs
# clearance 2 or lower: run it from probed), fdisk and mkfs (changing
# partition tables and writing volumes need clearance 3 or lower), sudo, sudod
# and sudokey (Docs/Sudo.md), mount and umount (clearance 3 or lower too:
# Docs/PartitionedDisk.md), update (clearance 1: Docs/Signing.md), and the
# file programs mkdir, rmdir, rm, mv, cp, touch and chmod
# (their shared code in Src/user/filetools), reboot (clearance 3 or lower),
# pkg (run through sudo to link packages and their libraries: on the
# signed QOS volume, not data/bin, which anyone may change; Docs/Packages.md),
# useradd, and cores (clearance 3 or lower to change something).
# sh's initial PATH has /sbin after /bin.
DAEMON_PROGRAMS="probed nettermd sshd ntpdate wayland g19d fdisk mkfs sudo sudod sudokey mount umount update mkdir rmdir rm mv cp touch chmod reboot pkg kill useradd cores netmod"
# A release image has neither the module probe (raw disk access, which
# passes by the files' clearances) nor its daemon probed (Docs/Signing.md)
without_word() {
	echo " $2 " | sed "s/ $1 / /; s/^ //; s/ \$//"
}
if [ "$QOS_RELEASE" = 1 ]; then
	MODULES=$(without_word probe "$MODULES")
	PROGRAMS=$(without_word probed "$PROGRAMS")
	DAEMON_PROGRAMS=$(without_word probed "$DAEMON_PROGRAMS")
fi
# program_file NAME: its file (bin/NAME on the QOS volume, a daemon
# sbin/NAME; on the data partition data/bin/NAME, or of a test program
# test/NAME)
program_file() {
	case " $DATA_PROGRAMS " in
	*" $1 "*) echo "data/bin/$1"; return ;;
	esac
	case " $TEST_PROGRAMS " in
	*" $1 "*) echo "test/$1" ;;
	*)
		case " $DAEMON_PROGRAMS " in
		*" $1 "*) echo "sbin/$1" ;;
		*) echo "bin/$1" ;;
		esac ;;
	esac
}
# is_on_data_partition NAME: whether NAME is one of DATA_PROGRAMS or TEST_PROGRAMS
is_on_data_partition() {
	case " $DATA_PROGRAMS $TEST_PROGRAMS " in
	*" $1 "*) return 0 ;;
	*) return 1 ;;
	esac
}

# The libraries for programs (Src/user/libraries/NAME, built by the same
# CMake project as the programs, file lib/libNAME.so)
LIBRARIES="syslog"
# build_library NAME: Output/libraries/libNAME.so
build_library() {
	build_program_libraries
	configure_programs
	$CMAKE --build $OUT/cmake --target "$1" -- --quiet || exit 1
	mkdir -p $OUT/libraries
	cp "$OUT/cmake/libraries/$1/lib$1.so" "$OUT/libraries/lib$1.so"
}

# The data files: Src/NAME as etc/NAME, stored as they are. primesN.txt:
# one byte each, so each has a sector that primes can write its result
# into
DATA_FILES="motd.txt fstest.dat primes1.txt primes2.txt primes3.txt primes4.txt network.conf display.conf hotkeys.conf tcp.conf hosts resolv.conf hostname passwd group clearances links.conf libpaths mounts.conf"
# The clearance NAME requires to change: 3 for the users and groups and the mounts (sudo)
data_file_clearance() {
	case $1 in
	passwd|group|clearances|mounts.conf) echo 3 ;;
	*) echo 4 ;;
	esac
}
build_data() {
	for data_file in $DATA_FILES; do
		cp "Src/$data_file" "$OUT/$data_file.prt"
	done
	build_trusted_keys
}

# keep_room: Output/qos.img made longer, if needed, so that at least
# FREE_SECTORS (1MB) are free for programs to write: --grow makes it
# exactly as long as its files (the QOS format allows 65535 sectors)
FREE_SECTORS=2048
keep_room() {
	free=$("$QOSFS" "$IMAGE" info | sed -n 's/^free *\([0-9]*\) sectors.*/\1/p')
	sectors=$(( $(wc -c < "$IMAGE") / 512 ))
	if [ -n "$free" ] && [ "$free" -lt "$FREE_SECTORS" ]; then
		target=$((sectors + FREE_SECTORS - free))
		[ "$target" -gt 65535 ] && target=65535
		truncate -s $((target * 512)) "$IMAGE"
	fi
}

# put_libraries FILE...: shared libraries for programs into lib/ on the
# image (it grows), each signed (a copy: $OUT/libraries/signed). ports.sh puts a port's when it
# installs them, compile.sh every one installed in the programs' sysroot
# (Output/picolibc/usr/lib/*.so), since it makes the images anew.
put_libraries() {
	"$QOSFS" "$IMAGE" ls lib > /dev/null 2>&1 || qosfs_run "$IMAGE" mkdir lib
	mkdir -p "$OUT/libraries/signed"
	for library in "$@"; do
		echo "  lib/${library##*/}:"
		# a signed copy (the ports' own stay as they are: programs link them)
		signed_library=$OUT/libraries/signed/${library##*/}
		cp "$library" "$signed_library"
		sign_part "$signed_library"
		qosfs_run "$IMAGE" put -c 4 --grow "$signed_library" "lib/${library##*/}"
	done
	keep_room
}

# image_put IMAGE PATH PART [OPTION...]: Output/PART.prt as file PATH of
# IMAGE (options for qosfs put: -x, --grow, --force), a program or module
# (-x, -m) signed first if it isn't (ensure_signed); its output indented,
# and a failure stops the build (sh has no pipefail)
image_put() {
	put_image=$1; put_path=$2; put_part=$3; shift 3
	case " $* " in
	*" -x "*|*" -m "*) ensure_signed "$OUT/$put_part.prt" ;;	# programs and modules
	esac
	qosfs_run "$put_image" put "$@" "$OUT/$put_part.prt" "$put_path"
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
