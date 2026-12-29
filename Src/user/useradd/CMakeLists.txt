add_executable(useradd useradd.cpp ../accounts/changes.cpp)
target_link_libraries(useradd PRIVATE userenv)
