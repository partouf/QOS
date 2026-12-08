#!/bin/sh
# qos-link.sh LINKER ARGUMENTS...: links a program (the toolchain's
# CMAKE_<LANG>_LINK_EXECUTABLE) with the shared libraries' own libraries
# added. What a library uses from the C library is bound to the program's
# at load (cmake/qos-toolchain.cmake), so it must be linked into the
# program; ld does that only for libraries it reads before picolibc, not
# for those it loads through DT_NEEDED at the end of the link (libcurl.so's
# libssl.so and libcrypto.so). So every library the shared libraries on
# the line need, at any depth and found in a -L directory, goes in front of
# the system libraries (the first --start-group), not --as-needed (ld would
# drop them, and their needs with them).
set -e
linker=$1
shift
READELF=${READELF:-readelf}

directories=""
libraries=""
for argument in "$@"; do
	case $argument in
	-L*) directories="$directories ${argument#-L}" ;;
	*.so) libraries="$libraries $argument" ;;
	esac
done
for argument in "$@"; do
	case $argument in
	-l*)
		for directory in $directories; do
			if [ -f "$directory/lib${argument#-l}.so" ]; then
				libraries="$libraries $directory/lib${argument#-l}.so"
				break
			fi
		done
		;;
	esac
done

# needed_of LIBRARY: the names in its DT_NEEDED
needed_of() {
	"$READELF" -d "$1" | sed -n 's/.*(NEEDED).*\[\(.*\)\]$/\1/p'
}

added=""
pending=$libraries
while [ -n "$pending" ]; do
	next=""
	for library in $pending; do
		for name in $(needed_of "$library"); do
			for directory in $directories; do
				candidate="$directory/$name"
				if [ -f "$candidate" ]; then
					case " $added " in
					*" $candidate "*) ;;
					*)
						added="$added $candidate"
						next="$next $candidate"
						;;
					esac
					break
				fi
			done
		done
	done
	pending=$next
done

if [ -z "$added" ]; then
	exec "$linker" "$@"
fi
is_inserted=0
for argument in "$@"; do
	shift
	if [ $is_inserted = 0 ] && [ "$argument" = -Wl,--start-group ]; then
		# shellcheck disable=SC2086
		set -- "$@" -Wl,--no-as-needed $added -Wl,--as-needed
		is_inserted=1
	fi
	set -- "$@" "$argument"
done
exec "$linker" "$@"
