# libsolv (https://github.com/openSUSE/libsolv, BSD-3-Clause): the SAT
# solver for package dependencies behind zypper, dnf and mamba, for pkg's
# resolver (Docs/Packages.md). Only its core (libsolv.a, <solv/*.h>):
# the pool, the solver and transaction ordering, filled from code; no
# libsolvext (repository formats, compression, testcases), no tools, no
# bindings. Static (in the sysroot, linked into pkg: no place in lib/).
# Built with CMake's configure, then only the target libsolv (the tools
# need libsolvext), so installed here by hand.
PORT_VERSION=0.7.42
PORT_URL=https://github.com/openSUSE/libsolv/archive/refs/tags/0.7.42.tar.gz
PORT_SHA256=01d30c5c60c2f07f6f9427d325ab34d6414e5c6a812b1008cb469fb05e4c310d
PORT_SOURCE=libsolv-0.7.42
PORT_LIBRARIES=""

port_build_custom() {
	cmake -S "$PORT_SOURCE_DIR" -B . -G Ninja -DCMAKE_TOOLCHAIN_FILE="$QOS_ROOT/cmake/qos-toolchain.cmake" \
		-DCMAKE_BUILD_TYPE=Release -DQOS_OUTPUT="$QOS_OUTPUT" -DQOS_ARCH="$QOS_ARCH" \
		-DDISABLE_SHARED=ON -DENABLE_STATIC=ON -DMULTI_SEMANTICS=ON -DENABLE_ZLIB_COMPRESSION=OFF -DWITHOUT_COOKIEOPEN=ON \
		-DCMAKE_INSTALL_PREFIX="$PORT_PREFIX"
	cmake --build . --target libsolv
	mkdir -p "$PORT_PREFIX/include/solv" "$PORT_PREFIX/lib"
	cp src/libsolv.a "$PORT_PREFIX/lib/"
	for header in bitmap evr hash policy poolarch poolvendor pool poolid pooltypes queue solvable solver solverdebug \
		repo repodata repo_solv repo_write util selection strpool dirpool knownid transaction rules problems chksum \
		dataiterator; do
		cp "$PORT_SOURCE_DIR/src/$header.h" "$PORT_PREFIX/include/solv/"
	done
	cp src/solvversion.h "$PORT_PREFIX/include/solv/"
}
