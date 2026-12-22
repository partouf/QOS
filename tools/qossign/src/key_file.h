// QOS's signing keys on the build machine (Docs/Signing.md): one file per
// key, binary:
//
//   0   8  magic "QOSKEY1\n"
//   8   1  kind: 0 release, 1 development (qos::signed_file::KeyKind)
//   9   1  1 if the seed is encrypted (release keys), else 0
//   10  6  reserved, 0
//   16  16 salt (Argon2id), 0 when not encrypted
//   32  24 nonce (XChaCha20-Poly1305), 0 when not encrypted
//   56  16 its MAC, 0 when not encrypted
//   72  32 the seed, encrypted or not
//   104 32 the public key
//
// Encrypted: the key is Argon2id of the passphrase and the salt (64MB, 3
// passes, one lane), the additional data the first 16 bytes and the
// public key.
#pragma once

#include "qos/signed_file.h"

#include <optional>
#include <string>

namespace qossign::key_file {

struct Key {
	qos::signed_file::KeyKind kind;
	qos::signed_file::SecretKey secret;	// wipe it when done (forget)
	qos::signed_file::PublicKey public_key;
};

// Make a new key at path (not there yet); passphrase: for a release key
bool make(qos::signed_file::KeyKind kind, const std::string &path, const std::string &passphrase);

// A key file's kind and public key, without unlocking it
struct Public {
	qos::signed_file::KeyKind kind;
	bool is_encrypted;
	qos::signed_file::PublicKey key;
};
std::optional<Public> read_public(const std::string &path);

// The key, unlocked with passphrase if it is encrypted; nullopt if the
// file isn't a key or the passphrase is wrong
std::optional<Key> unlock(const std::string &path, const std::string &passphrase);

void forget(Key &key);

} // namespace qossign::key_file
