add_executable(spawntest spawntest.c)
# a POSIX program: errno allowed (Src/user/CMakeLists.txt)
set_property(TARGET spawntest PROPERTY QOS_POSIX ON)
