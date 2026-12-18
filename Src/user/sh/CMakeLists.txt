add_executable(sh sh.cpp builtins.cpp commands.cpp history.cpp programs.cpp status.cpp terminal.cpp timing.cpp variables.cpp words.cpp)
target_link_libraries(sh PRIVATE programs)
# a POSIX program: errno allowed (Src/user/CMakeLists.txt)
set_property(TARGET sh PROPERTY QOS_POSIX ON)
