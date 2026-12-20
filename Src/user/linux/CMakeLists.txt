add_executable(linux linux.cpp execution.cpp children.cpp elf_file.cpp initial_stack.cpp system_calls.cpp sockets.cpp threads.cpp translation.cpp files.cpp memory.cpp
	directories.cpp framebuffer.cpp process.cpp raw_keys.cpp sound.cpp waiting.cpp
	detail/file_system_kinds.cpp detail/socket_messages.cpp detail/terminal_settings.cpp)
# its own headers by their path from this folder ("detail/terminal_settings.h")
target_include_directories(linux PRIVATE "${CMAKE_CURRENT_LIST_DIR}")
# its threads are libpthread's (threads.cpp)
find_package(Threads REQUIRED)
target_link_libraries(linux PRIVATE display hdaudio memory programs threads Threads::Threads)
# a POSIX program: errno allowed (Src/user/CMakeLists.txt)
set_property(TARGET linux PROPERTY QOS_POSIX ON)
# In the 64-bit image the Linux program is at 0x400000, where QOS's start:
# this one above it, below the heap (Docs/LinuxPrograms.md)
if(QOS_ARCH STREQUAL "x86_64")
	target_link_options(linux PRIVATE "-Wl,-Ttext-segment=0x8000000")
endif()
