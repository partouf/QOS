# Two test packages for pkg (Docs/Packages.md, tools/pkg_test.sh): greet,
# a shared library (lib/libgreet.so), and hello, a program that needs it.
# Built with QOS's toolchain:
#   cmake -S tools/pkg_test -B Output/ports/pkgtest/build -G Ninja \
#     -DCMAKE_TOOLCHAIN_FILE=$PWD/cmake/qos-toolchain.cmake -DQOS_OUTPUT=$PWD/Output/x86_64 -DQOS_ARCH=x86_64
cmake_minimum_required(VERSION 3.25)
project(pkg_test C)
add_library(greet SHARED greet.c)
add_executable(hello hello.c)
target_link_libraries(hello PRIVATE greet)
