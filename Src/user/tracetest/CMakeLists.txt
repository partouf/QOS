# Needs the ports libstdcxx, libbacktrace and cpptrace (./ports.sh
# libstdcxx libbacktrace cpptrace); without them the program only says so.
# -g: cpptrace finds names, files and lines in the debug information;
# -frtti: cpptrace is built with it (its exception classes' vtables)
find_library(CPPTRACE cpptrace)
find_library(BACKTRACE backtrace)
if(CPPTRACE AND BACKTRACE)
	add_executable(tracetest tracetest.cpp)
	target_compile_options(tracetest PRIVATE -fexceptions -frtti -g)
	target_compile_definitions(tracetest PRIVATE CPPTRACE_STATIC_DEFINE)
	target_link_libraries(tracetest PRIVATE "${CPPTRACE}" "${BACKTRACE}")
else()
	add_executable(tracetest no_cpptrace.cpp)
endif()
