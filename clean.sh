#!/bin/sh
# Remove everything the build generates: the Output/ directory
# (images, parts, objects, ELF, map, listing, generated assembly).
# Nothing outside Output/ is touched.
set -e

cd "$(dirname "$0")"

if [ ! -d Output ]; then
	echo "nothing to clean"
	exit 0
fi

echo "removing $(pwd)/Output"
rm -rf -- Output
