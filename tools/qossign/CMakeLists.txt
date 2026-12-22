# qossign: makes QOS's signing keys and signs files on the build machine
# (Docs/Signing.md), with Monocypher and the signature code QKernel uses
# (Src/cpp/signing/signed_file.cpp).
#
#   cmake -S tools/qossign -B Output/qossign -G Ninja
#   cmake --build Output/qossign
#   Output/qossign/qossign sign ~/.config/qos/signing/development.key Output/x86_64/fs.prt
#
# Uses gcc 16.2 from /opt/compiler-explorer unless another compiler is
# given (-DCMAKE_CXX_COMPILER=... or CXX=...).
cmake_minimum_required(VERSION 3.28)

set(QOSSIGN_DEFAULT_CXX /opt/compiler-explorer/gcc-16.2.0/bin/g++)
set(QOSSIGN_DEFAULT_CC /opt/compiler-explorer/gcc-16.2.0/bin/gcc)
if(NOT DEFINED CMAKE_CXX_COMPILER AND NOT DEFINED ENV{CXX} AND EXISTS ${QOSSIGN_DEFAULT_CXX})
	set(CMAKE_CXX_COMPILER ${QOSSIGN_DEFAULT_CXX})
	set(CMAKE_C_COMPILER ${QOSSIGN_DEFAULT_CC})
endif()

project(qossign LANGUAGES C CXX)

if(NOT CMAKE_BUILD_TYPE)
	set(CMAKE_BUILD_TYPE Release)
endif()
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

set(QOS_ROOT ${CMAKE_CURRENT_SOURCE_DIR}/../..)

add_executable(qossign
	src/main.cpp
	src/key_file.cpp
	src/passphrase.cpp
	src/host_files.cpp
	${QOS_ROOT}/Src/cpp/signing/signed_file.cpp
	${QOS_ROOT}/third_party/monocypher/src/monocypher.c
)
target_include_directories(qossign PRIVATE src ${QOS_ROOT}/Src/cpp/include)
target_compile_features(qossign PRIVATE cxx_std_26)
target_compile_options(qossign PRIVATE $<$<COMPILE_LANGUAGE:CXX>:-Wall -Wextra -Wpedantic -Wconversion -Wshadow>)
# The compiler's libstdc++ isn't on the system's library path: link it in.
target_link_options(qossign PRIVATE -static-libstdc++ -static-libgcc)
