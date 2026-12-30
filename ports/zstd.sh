# Zstandard (https://github.com/facebook/zstd, BSD-3-Clause): only its
# decompressor, a static library in the sysroot (-lzstd, <zstd.h>), for
# pkg: Ubuntu's .deb packages are compressed with it (Docs/Packages.md).
# Single-threaded, no assembly, no old formats; -O2, since -Os makes a
# decompressor several times slower.
PORT_VERSION=1.5.7
PORT_URL=https://github.com/facebook/zstd/releases/download/v1.5.7/zstd-1.5.7.tar.gz
PORT_SHA256=eb33e51f49a15e023950cd7825ca74a4a2b43db8354825ac24fc1b7ee09e6fa3
PORT_SOURCE=zstd-1.5.7/build/cmake
PORT_OPTIONS="-DZSTD_BUILD_PROGRAMS=OFF -DZSTD_BUILD_TESTS=OFF -DZSTD_BUILD_CONTRIB=OFF -DZSTD_BUILD_SHARED=OFF
	-DZSTD_BUILD_STATIC=ON -DZSTD_BUILD_COMPRESSION=OFF -DZSTD_BUILD_DICTBUILDER=OFF -DZSTD_MULTITHREAD_SUPPORT=OFF
	-DZSTD_LEGACY_SUPPORT=OFF -DCMAKE_C_FLAGS=-DZSTD_DISABLE_ASM=1 -DCMAKE_C_FLAGS_RELEASE=-O2"
PORT_LIBRARIES=""
