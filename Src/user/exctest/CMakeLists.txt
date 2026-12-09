# -fexceptions is all it takes: tools/qos-driver.sh (under i686-qos-g++) then links the port
# libstdcxx's exception libraries (./ports.sh libstdcxx); without them the
# program only says so
if(EXISTS "${CMAKE_SYSROOT}/usr/lib/libstdc++_eh.a" AND EXISTS "${CMAKE_SYSROOT}/usr/lib/libgcc_eh.a")
	add_executable(exctest exctest.cpp)
	target_compile_options(exctest PRIVATE -fexceptions)
else()
	add_executable(exctest no_exceptions.cpp)
endif()
