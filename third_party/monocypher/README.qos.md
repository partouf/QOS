# Monocypher in QOS

[Monocypher](https://monocypher.org), a small, audited cryptographic library
in one C file and header (`src/monocypher.c`, `src/monocypher.h`), with its
`LICENCE.md` (dual: 2-clause BSD or CC0, take either). It needs only
`<stddef.h>` and `<stdint.h>`, so it builds freestanding (ring 0). For the
random number generator of `Docs/Random.md`: ChaCha20
(`crypto_chacha20_ietf`, RFC 8439) as the generator, BLAKE2b
(`crypto_blake2b`, RFC 7693) to condition the harvested noise into a seed,
`crypto_wipe` to clear keys. Checked against the RFCs' test vectors by the
host test `tools/tests/run.sh monocypher`.

Source: release 4.0.3, <https://monocypher.org/download/monocypher-4.0.3.tar.gz>
(the same file as the GitHub release asset),
SHA-256 `8cc9bc341a66249016db9bd70e9142d8d0aef9945973744b1ac05dbc55d8ee66`;
only `src/monocypher.c`, `src/monocypher.h` and `LICENCE.md` are kept
(not `src/optional/`, the tests or the documentation).

No local patches.
