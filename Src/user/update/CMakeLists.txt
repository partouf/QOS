# The signature code QKernel uses (Docs/Signing.md) and Monocypher, compiled in
add_executable(update update.cpp client.cpp daemon.cpp installing.cpp protocol.cpp monocypher.cpp
	${QOS_ROOT}/Src/cpp/signing/signed_file.cpp)
