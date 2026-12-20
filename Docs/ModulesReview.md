# Ring 0 modules: a review of typing and modern C++

The file:line references below predate the split of each `*_module.cpp` into its exports and the module's own files (the module's code moved to `disk.cpp`, `devices.cpp`, `cards.cpp`, ...: `Docs/Modules.md`).

**State on 2026-12-16.** Solved: enum class parameters, `std::byte` spans and `UserBuffer` (section 1, points 1, 3 and 4); typed handles for `ata`'s disks and `channels`' channels and terminals (2); `ata::Scheme` and `perf::Vendor` (4); `e1000`'s unused exports (7); `hex()`, the file-scope `using namespace` and `[[nodiscard]]` on the exports of that time (8). Still open: structs as parameters (1, point 2) and pointers for `MODULES_ONLY` (1, point 5); the other plain numbers (2), the sentinels (3), the `bool` and flag parameters (4), `void *` with a count and a shared type for device registers (5), section 6, the double address types and `thermal`'s own `cpuid` (7), `programs::run`'s packing in its header (8). `module_api::VERSION` is 7 already (for the groups), so the ABI change below would make it 8.

Reviewed: every module in `Src/modules/`, the interfaces `qos/modules/*.h`, the module runtime `Src/cpp/module/` and `qos/abi/module_api.h`. Each change below is marked with what it touches:
**(a)** inside a module only; **(b)** the typed wrappers in an interface header, with no ABI change; **(c)** `module_api.h` and/or QKernel (an ABI change; `qos/abi/` is the `./compile.sh` row).

**Verdict.** The modules come from two generations. `netstack`, `netsockets` and `netterm` are modern C++. They use enum-class handles (`Binding`, `Connection`, `Socket`), `std::expected`/`std::optional`, `[[nodiscard]]` (more than 100 times), designated initialisers, strong value types (`tcp::SequenceNumber`, `udp::Port`, `ipv4::Address`), `std::span<std::byte>` and `SpinLock::Hold`. The older modules (`ata`, `fs`, `channels`, `pci`, the three NIC drivers, `probe`, `perf`, `thermal`) are "C with classes". They use `std::uint32_t` for every kind of number, `bool` plus out-parameters, `0xFFFFFFFF` sentinels, `void *` plus a count, and globals made with a raw `new`.

The biggest single cause of weak typing is the export ABI, not the module code. Because it takes only integers, `string_view` and `span<char>`, every interface declares each export twice: a raw form and an `inline` typed overload built on `reinterpret_cast`. That adds 50 `reinterpret_cast`s and 49 `inline` functions in `qos/modules/*.h`, and 40 `static_cast<R (*)(...)>` overload picks in the export tables. Fix the ABI first (section 1), and most of the remaining work becomes mechanical.

## 1. The export ABI forces a raw, untyped layer — (c)

**What / where.** Structs travel as `std::span<char>` plus `reinterpret_cast` (`fs.h` `entry`/`status`, `pci.h` `device`/`bar`, `ata.h` `table`/`partition`, all of `netstack.h`/`netsockets.h`). Handles are `std::uint32_t` that the wrapper casts to an enum. The export tables must pick the raw overload by hand (`ata_module.cpp:251-257`, `netsockets_module.cpp:371-396`, `fs_module.cpp:471,475`). Every module also repeats "size must equal `sizeof(T)`, then `memcpy`" (`ata_module.cpp:200-210`, `fs_module.cpp:309,337,433`, `pci_module.cpp:221-240`, `netsockets_module.cpp:184-190`). `netstack` alone has this as a template (`copy_from`/`copy_to`, `netstack_module.cpp:140-157`).

**Why it matters.** The raw form can still be called with any span, so a wrong size fails only at run time (`false`). Every export is declared twice. The typed wrappers are implementation in headers, against the rules in CLAUDE.md and `Docs/Modules.md` ("declarations only").

**Suggested change** (manglings checked with g++ 16.2 `-m32`):
1. **enum class parameters** (at most 32 bits, declared in the module's namespace): one `VALUE` word, mangled `NS_<len><name>E`, e.g. `_ZN10netsockets5closeENS_6SocketE`. The name comes from C++26 reflection: `std::meta::identifier_of(^^T)` works with g++ 16.2 and `-freflection` (needed only in the module flags, because only `export_function` mangles). `static_assert` that `parent_of(^^T)` is the module's namespace. The kernel needs no change, since it only compares strings. The module must still treat the value as untrusted: use a `switch` with a `default`.
2. **`T &` / `const T &` of a trivially copyable struct in the module's namespace**, for out and in data: one word, mangled `RNS_5EntryE` / `RKNS_5EntryE`. This needs new `Arg` kinds (`OUT_OBJECT`, `IN_OBJECT`) that carry `sizeof(T)`, so the kernel checks `[p, p + size)` as it does for spans. That changes the `Signature` layout: bump `VERSION` to 7. This one change removes every `span<char>` struct wrapper, every `static_cast` overload pick and every hand-written size check, and it uses 1 argument word instead of 2.
3. **`std::span<std::byte>` / `std::span<const std::byte>`** (`St4spanIKSt4byteLj4294967295EE`). Data buffers become bytes, and the `std::byte`→`char` casts in the `netstack.h`/`netsockets.h` wrappers go away.
4. **Remove `UserBuffer`.** No module uses it any more; it remains only in `module_api.h`'s example. `std::span<const std::byte>` covers it.
5. Optional: let **`MODULES_ONLY` exports take pointers and 64-bit integers**. Ring 0 callers call `Export::address` directly and never go through `INT 0x81`. That would remove `netdev`'s `std::uintptr_t` device (section 5) and `ata::read_partition`'s `lba_low`/`lba_high` split (`ata.h:141`).

After this, the interface headers are declarations only again, and the rest of this document is ordinary per-module work.

## 2. Handles and ids are bare `std::uint32_t` — (a) now, at the boundary (c) 1

**Where.** `channels::connections::connect(program, channel, kind, terminal)` takes three `uint32_t` in a row (`connections.h:61`). `channels.h` `IN/OUT/ERR` are integers. Disk numbers in `ata`/`fs`/`probe` are plain integers. `pci::read(bus, slot, function, offset)` takes four (`pci.h:89`), and `thermal` calls it as `pci::read(0, sensor.slot, amd::MISC_FUNCTION, amd::REPORTED_TEMPERATURE)`. `netsockets`' `StreamTable` uses `uint32_t` numbers (`streams.h:36-42`) while its own `SocketTable` uses `Socket`. Program numbers are integers everywhere (`programs.h:42`), as are event topics, mailboxes and subscriptions (`events.h:76-90`; both of these are QKernel's).

**Why.** Swapped arguments compile silently. Handles of different kinds mix.

**Change.** Follow `netstack.h`'s pattern, `enum class X : std::uint32_t { NONE = ... }`, for `ata::Disk`, `channels::Channel`, `channels::Terminal`, `netsockets::Stream` inside `StreamTable`, `programs::Program` and `events::Topic`/`Mailbox` (the last two are QKernel: (c)). For PCI, use `pci::Location {bus, slot, function}` with a `constexpr` `packed()` into one word. Use these types inside the modules now (a). They cross the boundary directly once 1.1 exists.

## 3. Sentinels and `bool` instead of `std::optional` / `std::expected` — (a)(b)

**Where.**
- **Ambiguous sentinels.** `pci::read` returns `NONE = 0xFFFFFFFF` for bad arguments (`pci_module.cpp:252`), which is also what an absent device reads.
- **One sentinel for two meanings.** `fs::NO_SIZE` means both "a directory has no size" and "the read or write failed", with no reason given (`fs.h:34`, `fs_module.cpp:359,383`).
- **A sentinel of the wrong kind.** `channels::available` returns `NO_MODES` for "not a terminal" (`channels_module.cpp:121`).
- **Two sentinels for one kind of value.** `programs` has `NONE = 0` and `FAILED = 0xFFFFFFFF` (`programs.h:42,48`).
- **Other sentinels and clamps.** `thermal::NO_TEMPERATURE = INT32_MIN`. `PortAllocator::next` returns 0 (`port_allocator.h:31`). `ata::sectors` clamps to `0xFFFFFFFF` (`ata_module.cpp:164`).
- **`bool` plus out-parameters.** Inside `fs` this is everywhere: `Volume::lookup(path, Found &, bool &is_root)`, `read(..., std::uint32_t &done)`, `next_cluster(c, std::uint32_t &next)`, `free_slot(dir, &sector, &offset)` (`fat_volume.h:40-59`, `fat16.h`/`fat32.h`). Plain `bool` results give no reason: `ata`, `fs`, `pci`, `channels`.

**Change.**
- Inside modules (a): return `std::optional<T>` / `std::expected<T, Refusal>`. `fs` already has `fat::Refusal`. A `Lookup` result could be a variant of root and found entry.
- At the boundary: **results may already be enums** (`valid_result`, `qos/abi/detail/module_api_function.h`), and return types are not part of the mangled name. So the raw declarations can return `SendResult`, `ReceiveResult`, ... today instead of `uint32_t` plus a cast (b).
- One error convention for all modules: `0` = success, else `Error + 1`, as `netstack`/`netsockets` do. Give `fs` and `ata` an error enum, and the typed layer returns `std::expected`. The `result - 1` decode is written 9 times (`netstack.h:313…369`, `netsockets.h:154…293`). Make it one template. `qos/modules/` may include nothing from `qos/`, so this needs one allowed, template-only `qos/modules/export.h` in `check_includes`, or it disappears with 1.2 (error as the result, value by reference).

## 4. `bool` parameters, flag words, closed sets as integers — (a)(b)

**Where.**
- **`bool` parameters.** `channels::connect_file(..., bool append)` (`channels.h:85`). `AhciPort::run(..., bool is_write)` (`ahci_port.h:55`). `AtaDisk{PRIMARY, false}`, where `false` means master (`ata_module.cpp:37-40`).
- **Closed sets as integer constants.** `ata::Table::scheme` is a `uint32_t` with `SCHEME_*` (`ata.h:74-94`), while the module's own `partition_table::Scheme` is an enum class and gets cast (`ata_module.cpp:204`). Also `perf::Info::vendor` `NONE/INTEL/AMD` (`perf.h:18-23`) and `probe::port_read(port, width)` with `width` 1, 2 or 4 (`probe.h:18`).
- **Flag words.** `channels` `MODE_*`, `pci` `BAR_*`, `ata` `GPT_*`/`PARTITION_*`, and the bit-packed `streams` argument of `programs::run` (QKernel).

**Change.** Use enum classes with a fixed underlying type for closed sets (`ata::Scheme`, `perf::Vendor`, `probe::Width`, `AtaDisk::Position`). The struct layout stays the same, so struct fields can change today (b). For bit sets, use an enum class plus `constexpr` `operator|`/`&` (a template or `constexpr` is allowed in headers). Replace `bool` parameters with a two-value enum class (`Append::YES`), or with two functions where the two cases really differ.

## 5. Untyped memory: `void *` plus count, integers for pointers, raw MMIO — (a), partly (c)

- **Buffers.** `Drive::read(lba, count, void *)` (`drive.h`), `BlockCache::read/write` (`block_cache.h:63-64`), `BlockDevice` (`qos/storage`, which stage 2 shares) and `fat::Volume::read/write(..., void *, count, &done)`. Callers rebuild the size from `count * SECTOR_SIZE` (`fs_module.cpp:51,57`), and nothing checks it. **Change:** `std::span<std::byte>` everywhere. Return the count as `std::optional<std::uint32_t>`/`expected`.
- **Pointers as integers.** `netdev::add`/`find` pass a `NetworkDevice *` as `std::uintptr_t` (`netdev.h:26,30`). Each driver casts on the way in (`e1000_module.cpp:361`), and the casts back are `interface.cpp:150` and `netdev_module.cpp:88`. **Change:** typed wrappers in `qos/net/network_device.h` (that header may include `qos/modules/netdev.h`), such as `register_device(name, number, NetworkDevice &)` and `NetworkDevice *find_device(...)`; or 1.5. In QKernel, `memory::allocate`/`map_device` return `uintptr_t` (`memory.h`; `module_runtime.cpp:38,60` casts) — (c): return `void *`.
- **MMIO.** There are five hand-written copies of `*reinterpret_cast<volatile std::uintN_t *>(base + offset)`: `e1000_module.cpp:227`, `rtl8139_module.cpp:198-221`, `r8169_module.cpp:301-315`, `ahci_port.cpp:42-65` and `ahci_controller.cpp:38`. Register offsets and bit masks are the same kind of `uint32_t` constant (`e1000_module.cpp:48-88`), so `write(STATUS_LU, CTRL)` compiles. **Change:** one `Mmio` template next to `inb`/`outb` in `qos/io.h`, with typed `Register<std::uint16_t>{0x3C}` constants so the access width follows from the register (a basic header: the `./compile.sh` row).

## 6. Ownership and global state — (a)

**Where.** Modules had no global constructors then (QKernel runs them since 2026-12-19, `Modules.md`), so global tables are pointers filled by `new` in `init()`: `pci` (`std::vector<Found> *devices`, `pci_module.cpp:214`), `netsockets_module.cpp:168-169` and `netstack_module.cpp:182-184`. The drivers keep `std::vector<Card *>` with `new Card`. `fs` uses aligned storage plus placement `new` (`fs_module.cpp:113,217,226`). `partition_map.cpp:95-99` and `tcp_table.cpp:120` use raw `new[]`. Two manual `try_lock`/`unlock` pairs remain: `interface.cpp:126-134` and `tcp_table.cpp:836-841`.

**Change.**
- Add one `qos::Global<T>` template: union storage, a `constexpr` constructor, a trivial destructor and `emplace()`. It replaces both the `T *` + `new` pattern and the aligned-storage pattern, and `(*detail::devices)[i]` becomes `devices->at(i)`.
- Use `std::unique_ptr` / `std::vector` for owned arrays and cards. They need no exceptions.
- Add a `SpinLock::TryHold` RAII guard with an `explicit operator bool`.

## 7. Consistency between modules

- **Errors:** `bool` (`ata`, `fs`, `pci`, `channels`), sentinel counts (`fs`, `channels`), result enums (`netstack` UDP) and `std::expected` (TCP, `netsockets`). Pick the convention from section 3.
- **Duplicated types.** `Address`/`Endpoint` exist four times: `netstack.h`, `netsockets.h`, `udp.h` and `tcp_segment.h`, and `udp::Port` ≡ `tcp::Port`. `netsockets` converts them octet by octet (`netsockets_module.cpp:53-62,101,247`). **Change:** inside `netstack`, one `Port`/`Endpoint` (a). Across the interfaces, `std::bit_cast` between the identical layouts (the `static_assert`s on their sizes are already there).
- **Duplicated code.** `thermal` has its own `cpuid` (`thermal_module.cpp:37-41`) beside `qos/cpuid.h`. `fat16.cpp:17-22` and `fat32.cpp:17-22` are the same boot-sector checks, and both have a `loaded_sector_ = 0xFFFFFFFF` sentinel where `std::optional` fits.
- **Naming.** The same handle is called `index` in some places and `terminal` in others (`terminals.h` vs `input.h`; `channels::show(index)`). Drivers say `card`, `thermal` says `sensor`, `netdev` says `number`.
- **Unused exports.** `e1000` exports `mac_address`/`is_link_up`/`send`/`receive` per card (`e1000.h`). Nothing calls them, and `r8169`/`rtl8139` export only `count`; `netdev` is the path. Remove them.

## 8. Where the code breaks the project's own style rules

- **Implementation in interface headers.** All 49 `inline` wrappers, and worst of all the argument packing of `programs::run` (`programs.h:136-166`, QKernel's). 1.2 fixes most of them. The packing belongs in a `.cpp`.
- **A file-scope `using namespace qos::storage::ata_disk::detail;`** at `ata_disk.cpp:119`. It goes against the "qualify names" rule: qualify the names instead.
- **Dead code.** `fs_module.cpp:120` `hex()` is never called.
- **`[[nodiscard]]`.** None of the declarations in `qos/modules/*.h` have it, yet `ata::write`, `fs::create` and `netsockets::open_client` must be checked. Adding it does not change the mangled names.

## What to do first (highest value, lowest risk)

1. **Done (2026-12-08):** `[[nodiscard]]` on the exports whose result must be checked (those returning `bool`, the handles, the send/receive results of `netstack` and `netsockets`, `events`' handles; not on release functions such as `close`, `unbind`, `tcp_abort`, whose `bool` only says whether it was open). The 48 call sites that ignored one were each handled: a check where it mattered (the card drivers' `netdev::add`, `netstack`'s `subscribe`, `probed`'s `rdmsr`), else an explicit `static_cast<void>` with the reason. `ata::Scheme` and `perf::Vendor` are enum classes; `hex()`, `e1000`'s four unused exports and `ata_disk.cpp`'s `using namespace` are gone. Not done: the raw declarations returning their enum, since steps 2 and 3 replace the raw/typed pairs with one typed declaration anyway.
   Originally: **(b) Header-only, no ABI change.** Add `[[nodiscard]]` to every export that returns `bool` or a handle. Let raw declarations return their enum (`SendResult`, ...). Turn `ata::Table::scheme` and `perf::Info::vendor` into enum classes. Remove `hex()`, the unused `e1000` exports and the `using namespace`.
2. **Partly done (2026-12-08):** `module_api.h` takes `enum` parameters (declared in the module's namespace; their names from `__PRETTY_FUNCTION__`, since QKernel's freestanding build has no `<meta>`, so no reflection) and `std::span<std::byte>`/`std::span<const std::byte>`; `UserBuffer` is gone; the mangling is checked against g++ at every build (`testmod/abi_checks.cpp`). `netsockets` and `netstack` pass their handles (`Socket`, `Stream`, `Listener`, `Binding`, `Connection`) and byte buffers directly, and return their results (`SendResult`, `ReceiveResult`, the handles) as enums; their pure cast wrappers are gone. Then `ata` (`ata::Disk`; sectors as `std::span<std::byte>`) and `channels` (`channels::Channel`, `channels::Terminal`; text stays `char`, as do `fs` and `serial`: text and files). QKernel no longer spells mangled names by hand: `symbols::find_export<channels::show>()` takes the name from the declaration (`module_api::mangled_name`), so a changed parameter type can't leave the kernel looking up a stale name. Changing an export's types changes its mangled name: port programs (built by `./ports.sh`, not by `compile.sh`) must be rebuilt (`./ports.sh --programs lua zlib curl`), or they fail with an unresolved import.
   Originally: **(c) `module_api.h` only, kernel unchanged.** Add enum-class parameters (reflection) and `std::span<std::byte>`, and remove `UserBuffer`. Then pass the handles (`Socket`, `Stream`, `Binding`, `Connection`, `Listener`, new `Disk`/`Terminal`/`Channel`) across the boundary directly, and delete the cast wrappers.
3. **(c) `module_api.h` + QKernel, `VERSION` 7.** Add `T &` / `const T &` object parameters. This brings the biggest payoff: the 50 `reinterpret_cast`s, the 40 overload casts and every size check plus `memcpy` go away, and the headers become declarations only. Do 1.5 (pointers and 64-bit values for `MODULES_ONLY`) in the same step.
4. **(a) Module internals,** one module at a time, starting with `fs` and `ata`:
   - `std::span<std::byte>` in `Drive`/`BlockCache`/`fat::Volume`
   - `optional`/`expected` instead of out-parameters
   - strong `Disk`/`Cluster`/`Location` types
   - `Global<T>`, `Mmio`, `TryHold`
5. **Consistency.** One error convention (`0` / `Error + 1`, `std::expected` in the typed layer) for `fs`, `ata`, `channels` and `pci`. One `Endpoint`/`Port` in `netstack`.
