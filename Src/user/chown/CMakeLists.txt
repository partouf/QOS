add_executable(chown chown.cpp ../accounts/changes.cpp ../filetools/command.cpp ../filetools/refusal.cpp)
target_link_libraries(chown PRIVATE userenv)
