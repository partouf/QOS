# Needs the ports libstdcxx and ftxui (./ports.sh libstdcxx ftxui:
# libstdc++.a, libftxui-dom.a, libftxui-screen.a
# and the headers in the sysroot); without it the program only says so
find_library(FTXUI_DOM ftxui-dom)
find_library(FTXUI_SCREEN ftxui-screen)
if(FTXUI_DOM AND FTXUI_SCREEN)
	add_executable(ftasklist ftasklist.cpp ending.cpp keys.cpp)
	find_library(STDCXX stdc++)
	target_link_libraries(ftasklist PRIVATE "${FTXUI_DOM}" "${FTXUI_SCREEN}" "${STDCXX}" programs cpus memory threads)
	include(${QOS_ROOT}/cmake/OptionalModules.cmake)
	qos_optional_modules(ftasklist thermal)
else()
	add_executable(ftasklist no_ftxui.cpp)
endif()
