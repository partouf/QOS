# Lua for QOS (ports/lua.sh): its sources as Lua's own Makefile builds them
# (target "generic": plain ISO C, no POSIX extras, so no popen and no
# dlopen), with QOS's toolchain instead of $(CC) for the link. LUA_SOURCE
# is the unpacked release.
cmake_minimum_required(VERSION 3.25)
project(lua C)

set(LUA_CORE lapi lcode lctype ldebug ldo ldump lfunc lgc llex lmem lobject lopcodes lparser lstate lstring
	ltable ltm lundump lvm lzio)
set(LUA_LIBRARIES lauxlib lbaselib lcorolib ldblib liolib lmathlib loadlib loslib lstrlib ltablib lutf8lib linit)
list(TRANSFORM LUA_CORE PREPEND "${LUA_SOURCE}/src/" OUTPUT_VARIABLE core_sources)
list(TRANSFORM LUA_LIBRARIES PREPEND "${LUA_SOURCE}/src/" OUTPUT_VARIABLE library_sources)
list(TRANSFORM core_sources APPEND ".c")
list(TRANSFORM library_sources APPEND ".c")

add_library(liblua STATIC ${core_sources} ${library_sources})
set_target_properties(liblua PROPERTIES OUTPUT_NAME lua)
target_include_directories(liblua PUBLIC "${LUA_SOURCE}/src")

add_executable(lua "${LUA_SOURCE}/src/lua.c")
target_link_libraries(lua PRIVATE liblua)

install(TARGETS liblua ARCHIVE DESTINATION lib)
install(FILES "${LUA_SOURCE}/src/lua.h" "${LUA_SOURCE}/src/luaconf.h" "${LUA_SOURCE}/src/lualib.h"
	"${LUA_SOURCE}/src/lauxlib.h" "${LUA_SOURCE}/src/lua.hpp" DESTINATION include)
