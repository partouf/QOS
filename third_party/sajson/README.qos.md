# sajson in QOS

[sajson](https://github.com/chadaustin/sajson), a JSON parser in one C++ header
(`include/sajson.h`) with its `LICENSE.txt` (MIT), for user programs. It parses
in place, uses no exceptions or thread-local storage and allocates with
`new (std::nothrow)` (in the program runtime, `Src/user/runtime/heap.cpp`). It
is not on the programs' standard include path: a program that uses it adds
`target_include_directories(NAME SYSTEM PRIVATE ${QOS_ROOT}/third_party/sajson/include)`
(`Src/user/jsontest`).

Source: sajson has no releases; this is commit
`68fe32ed6bcb5ac026671d6eadac9024a21c8b05` (2025-04-06),
<https://raw.githubusercontent.com/chadaustin/sajson/68fe32ed6bcb5ac026671d6eadac9024a21c8b05/include/sajson.h>,
SHA-256 `35db06976f4b2f23d390b04fc6f45f91dadc321f8cae4853e1d89d21ebc7a252`.

No local patches.
