add_executable(linux linux.cpp execution.cpp children.cpp elf_file.cpp initial_stack.cpp system_calls.cpp translation.cpp files.cpp memory.cpp
	directories.cpp framebuffer.cpp process.cpp raw_keys.cpp sound.cpp waiting.cpp)
target_link_libraries(linux PRIVATE display hdaudio programs)
