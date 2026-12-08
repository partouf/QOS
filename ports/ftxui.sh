# FTXUI (https://github.com/ArthurSonzogni/FTXUI, MIT): a C++ library for
# text user interfaces, in three layers: screen (a grid of cells with
# colours and styles), dom (elements and their layout: flexbox, tables,
# gauges, borders) and component (interactive widgets and an App driving a
# terminal). Docs/Ui.md.
#
# Built: screen and dom, as static libraries libftxui-screen.a and
# libftxui-dom.a (-lftxui-dom -lftxui-screen), with all of FTXUI's headers.
# Not yet component: its App runs tasks on threads (std::mutex,
# std::thread), which QOS programs don't have; QOS's own App (QOS's keys in,
# cells out) comes in its place. So the install is done here (CMake's
# install target would want component too).
PORT_VERSION=7.0.3
PORT_URL=https://github.com/ArthurSonzogni/FTXUI/archive/refs/tags/v7.0.3.tar.gz
PORT_SHA256=e7c62ffe19009759821b4f0f8df7f2a6fb83784c3a9f1477d81f56d3ee723c88
PORT_SOURCE=FTXUI-7.0.3

port_build_custom() {
	"${CMAKE:-cmake}" -S "$PORT_SOURCE_DIR" -B . -G Ninja -DCMAKE_TOOLCHAIN_FILE="$QOS_ROOT/cmake/qos-toolchain.cmake" \
		-DCMAKE_BUILD_TYPE=Release -DCMAKE_C_COMPILER="$QOS_GCC" -DCMAKE_INSTALL_PREFIX="$PORT_PREFIX" \
		-DFTXUI_BUILD_EXAMPLES=OFF -DFTXUI_BUILD_TESTS=OFF -DFTXUI_BUILD_DOCS=OFF -DFTXUI_QUIET=ON \
		&& "${CMAKE:-cmake}" --build . --target screen dom \
		&& mkdir -p "$PORT_PREFIX/include" "$PORT_PREFIX/lib" \
		&& cp -r "$PORT_SOURCE_DIR/include/ftxui" "$PORT_PREFIX/include/" \
		&& cp libftxui-screen.a libftxui-dom.a "$PORT_PREFIX/lib/"
}
