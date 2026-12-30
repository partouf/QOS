#!/bin/sh
# Builds the ext4 tests (ext4_image.cpp, ext4_changes_tool.cpp) with the host
# compiler and the sanitizers, files side by side, into Output/tests: what
# changed since the last time only.
set -e
cd "$(dirname "$0")/../.."
HOST_CXX=${HOST_CXX:-/opt/compiler-explorer/gcc-16.2.0/bin/g++}
HOST_LIB=${HOST_LIB:-/opt/compiler-explorer/gcc-16.2.0/lib64}
OBJ=Output/tests/ext4_obj
mkdir -p $OBJ
cat > $OBJ/Makefile <<MAKE
CXXFLAGS = -std=c++26 -O2 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all -ISrc/modules/fs -ISrc/cpp/include -MMD
SHARED = $(for f in Src/modules/fs/ext4/*.cpp Src/modules/fs/shared_lock.cpp Src/cpp/common/cpuid.cpp; do printf '%s ' "$OBJ/$(basename "$f" .cpp).o"; done)
all: Output/tests/ext4_image Output/tests/ext4_changes_tool
Output/tests/ext4_image Output/tests/ext4_changes_tool: Output/tests/%: $OBJ/%.o \$(SHARED)
	$HOST_CXX -fsanitize=address,undefined \$^ -o \$@ -Wl,-rpath,$HOST_LIB
$OBJ/%.o: Src/modules/fs/ext4/%.cpp
	$HOST_CXX \$(CXXFLAGS) -c \$< -o \$@
$OBJ/%.o: Src/modules/fs/%.cpp
	$HOST_CXX \$(CXXFLAGS) -c \$< -o \$@
$OBJ/%.o: Src/cpp/common/%.cpp
	$HOST_CXX \$(CXXFLAGS) -c \$< -o \$@
$OBJ/%.o: tools/tests/%.cpp
	$HOST_CXX \$(CXXFLAGS) -c \$< -o \$@
.SECONDARY:
-include $OBJ/*.d
MAKE
make -s -j "${JOBS:-8}" -f $OBJ/Makefile
