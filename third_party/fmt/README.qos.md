# {fmt} in QOS

The header-only part of [{fmt}](https://github.com/fmtlib/fmt) 12.2.1
(`include/` and `LICENSE`, MIT), for user programs. Programs don't include it
directly: they include `qos/runtime/format.h`, which sets the configuration QOS needs
(no locale, no exceptions, its own `fmt::assert_fail`, size options) and then
includes `<fmt/format.h>`.

Source: <https://github.com/fmtlib/fmt/archive/refs/tags/12.2.1.tar.gz>,
SHA-256 `449374d74f31b67796dece454d59b93e6f1538efcce0e9ac78000c98142c139e`.

## Local patches

- `include/fmt/format.h`, class `detail::uint128` (the fallback used where the
  compiler has no `__int128`, such as 32-bit x86): added `operator~`. In
  12.2.1 it is missing, so formatting a `long double` doesn't compile
  (`no match for 'operator~'` in the hexadecimal float code). Fixed upstream
  after 12.2.1 ("Fixed the fallback uint128 bitwise-not implementation", PR
  4813, in the 12.3.0 changelog). Drop the patch when updating to a release
  that has the fix.
