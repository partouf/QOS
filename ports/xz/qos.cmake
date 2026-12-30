# For xz on QOS (ports/xz.sh): its range decoder's x86-64 inline assembly
# is AT&T syntax, and QOS's compiler defaults to Intel's (for QOS's own
# headers, which xz doesn't include). Without link-time optimisation, so the
# link doesn't assemble xz's code and the C library's in one go.
# -O2: with QOS's usual -Os it unpacks several times slower.
add_compile_options(-masm=att -fno-lto -O2)
add_link_options(-fno-lto)
# QOS delivers no timer signals (alarm() would never fire): the xz
# program's progress display polls the clock where there is no SIGALRM
# (no_sigalrm.h, in each of its files: message.c and signals.c both ask)
file(GLOB xz_program_sources "${CMAKE_SOURCE_DIR}/src/xz/*.c")
set_source_files_properties(${xz_program_sources} PROPERTIES
	COMPILE_OPTIONS "-include;${CMAKE_CURRENT_LIST_DIR}/no_sigalrm.h")
