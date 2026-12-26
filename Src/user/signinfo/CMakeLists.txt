# signinfo: files' signatures (Docs/Signing.md), checked by QOS's signed-file
# code with Monocypher, compiled in as in sbin/pkg
add_executable(signinfo signinfo.cpp ${QOS_ROOT}/Src/user/pkg/monocypher.cpp ${QOS_ROOT}/Src/cpp/signing/signed_file.cpp)
