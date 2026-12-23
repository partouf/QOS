# Lua (https://www.lua.org): the interpreter as data/bin/lua (--programs:
# on the test disk; for a machine it is the package lua, Docs/Packages.md), the
# library liblua.a and its headers (lua.h, lualib.h, lauxlib.h) for
# programs that embed it. Lua's own Makefile links with $(CC); this builds
# its sources with ports/lua/CMakeLists.txt and QOS's toolchain instead,
# as its "generic" target (plain ISO C: no popen, no dlopen).
PORT_VERSION=5.5.1
PORT_URL=https://www.lua.org/ftp/lua-5.5.1.tar.gz
PORT_SHA256=1c4b4068d67061f2a2231ad2b5422e77acea1487ea9890f6320af614f4373dce
PORT_SOURCE=lua-5.5.1
PORT_PROGRAMS="lua:data/bin/lua"

port_build_custom() {
	"${CMAKE:-cmake}" -S "$QOS_ROOT/ports/lua" -B . -G Ninja -DCMAKE_TOOLCHAIN_FILE="$QOS_ROOT/cmake/qos-toolchain.cmake" \
		-DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX="$PORT_PREFIX" \
		-DLUA_SOURCE="$PORT_SOURCE_DIR" \
		&& "${CMAKE:-cmake}" --build . && "${CMAKE:-cmake}" --install .
}
