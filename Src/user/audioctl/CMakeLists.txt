add_executable(audioctl audioctl.cpp)
target_link_libraries(audioctl PRIVATE hdaudio)
