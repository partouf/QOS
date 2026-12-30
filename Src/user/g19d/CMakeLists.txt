add_executable(g19d g19d.cpp panel.cpp text_mode.cpp media_mode.cpp player.cpp sound_mode.cpp)
target_link_libraries(g19d PRIVATE display)
include(${QOS_ROOT}/cmake/OptionalModules.cmake)
qos_optional_modules(g19d hdaudio)
