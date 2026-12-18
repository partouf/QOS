add_executable(sh sh.cpp builtins.cpp commands.cpp history.cpp programs.cpp status.cpp terminal.cpp timing.cpp variables.cpp words.cpp)
target_link_libraries(sh PRIVATE programs)
