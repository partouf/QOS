// Signed files (qos/signed_file.h, Docs/Signing.md): signing and checking
// files of several sizes (empty, one block, blocks and a part), the trailer's
// layout, every way a check fails (no trailer, a key not trusted, a
// development key on a release image, a changed byte in the content, the
// table or the trailer), and the trusted key file's parser.
#include "qos/sha256.h"
#include "qos/signed_file.h"

#include "../../third_party/monocypher/src/monocypher.h"

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <string_view>
#include <vector>

namespace signing_test::detail {

namespace signed_file = qos::signed_file;

int checks = 0;
int failures = 0;

void check(const std::string &name, const bool passed)
{
	++checks;
	if (!passed) {
		++failures;
		std::printf("FAIL %s\n", name.c_str());
	}
}

struct KeyPair {
	signed_file::SecretKey secret;
	signed_file::PublicKey public_key;
};

KeyPair key_pair(const std::uint8_t seed_byte)
{
	std::uint8_t seed[32];
	std::memset(seed, seed_byte, sizeof(seed));
	KeyPair pair{};
	crypto_eddsa_key_pair(pair.secret.data(), pair.public_key.data(), seed);
	return pair;
}

std::vector<std::uint8_t> content_of_size(const std::size_t size)
{
	std::vector<std::uint8_t> content(size);
	for (std::size_t i = 0; i < size; ++i) {
		content[i] = static_cast<std::uint8_t>(i * 7 + 3);
	}
	return content;
}

std::vector<std::uint8_t> signed_copy(const std::vector<std::uint8_t> &content, const KeyPair &key,
	const std::uint32_t permissions = 0)
{
	std::vector<std::uint8_t> table(signed_file::table_bytes(static_cast<std::uint32_t>(content.size())));
	signed_file::Trailer trailer;
	signed_file::sign(content, key.secret, table, trailer, permissions);
	std::vector<std::uint8_t> file = content;
	file.insert(file.end(), table.begin(), table.end());
	const auto *const bytes = reinterpret_cast<const std::uint8_t *>(&trailer);
	file.insert(file.end(), bytes, bytes + sizeof(trailer));
	return file;
}

std::string hex(const signed_file::PublicKey &key)
{
	std::string text;
	char digits[3];
	for (const auto byte : key) {
		std::snprintf(digits, sizeof(digits), "%02x", byte);
		text += digits;
	}
	return text;
}

std::vector<signed_file::TrustedKey> keys_of(const std::string &text, signed_file::KeyLines &lines)
{
	lines = signed_file::parse_keys(text, {});
	std::vector<signed_file::TrustedKey> keys(lines.keys);
	static_cast<void>(signed_file::parse_keys(text, keys));
	return keys;
}

void sizes()
{
	const auto release = key_pair(1);
	signed_file::KeyLines lines;
	const auto keys = keys_of("release " + hex(release.public_key) + "\n", lines);
	for (const std::size_t size : {std::size_t{0}, std::size_t{1}, std::size_t{4096}, std::size_t{4097}, std::size_t{3 * 4096 + 100}}) {
		const auto content = content_of_size(size);
		const auto file = signed_copy(content, release);
		const auto name = "size " + std::to_string(size);
		check(name + ": file size", file.size() == signed_file::signed_size(static_cast<std::uint32_t>(size)));
		check(name + ": table size", signed_file::table_bytes(static_cast<std::uint32_t>(size))
			== ((size + 4095) / 4096) * 32);
		const auto checked = signed_file::check(file, keys, false);
		check(name + ": valid", checked.check == signed_file::Check::VALID && checked.content_size == size
			&& checked.kind == signed_file::KeyKind::RELEASE);
		const auto trailer = signed_file::trailer_of(std::span{file}.last(96), file.size());
		check(name + ": trailer found", trailer.has_value() && trailer->content_size == size);
		check(name + ": magic at the trailer's start", std::memcmp(file.data() + file.size() - 96, "QOS-SIGN", 8) == 0);
		check(name + ": trailer not found with another file size", !signed_file::trailer_of(std::span{file}.last(96), file.size() + 1));
	}
}

void failures_of_checks()
{
	const auto release = key_pair(1);
	const auto development = key_pair(2);
	const auto stranger = key_pair(3);
	signed_file::KeyLines lines;
	const auto keys = keys_of("release " + hex(release.public_key) + "\ndevelopment " + hex(development.public_key) + "\n", lines);
	const auto content = content_of_size(10000);

	check("unsigned", signed_file::check(content, keys, true).check == signed_file::Check::UNSIGNED
		&& signed_file::check(content, keys, true).content_size == content.size());
	check("too short to have a trailer", signed_file::check(content_of_size(10), keys, true).check == signed_file::Check::UNSIGNED);
	check("key not trusted", signed_file::check(signed_copy(content, stranger), keys, true).check == signed_file::Check::UNKNOWN_KEY);

	const auto by_development = signed_copy(content, development);
	const auto as_development = signed_file::check(by_development, keys, true);
	check("development key on a development image", as_development.check == signed_file::Check::VALID
		&& as_development.kind == signed_file::KeyKind::DEVELOPMENT);
	check("development key on a release image", signed_file::check(by_development, keys, false).check
		== signed_file::Check::UNKNOWN_KEY);

	const auto good = signed_copy(content, release);
	auto changed = good;
	changed[5000] ^= 1;
	check("a changed content byte", signed_file::check(changed, keys, false).check == signed_file::Check::CHANGED);
	changed = good;
	changed[content.size() + 40] ^= 1;	// in the table
	check("a changed table byte", signed_file::check(changed, keys, false).check == signed_file::Check::BAD_SIGNATURE);
	changed = good;
	changed[good.size() - 1] ^= 1;	// in the signature
	check("a changed signature byte", signed_file::check(changed, keys, false).check == signed_file::Check::BAD_SIGNATURE);
	changed = good;
	changed[good.size() - 96 + 20] = 2;
	check("an unknown permission", signed_file::check(changed, keys, false).check == signed_file::Check::UNSIGNED);
	changed[good.size() - 96 + 20] = 1;
	const auto forged = signed_file::check(changed, keys, false);
	check("a permission added after signing", forged.check == signed_file::Check::BAD_SIGNATURE && forged.permissions == 0);
	check("no permission unless given", signed_file::check(good, keys, false).permissions == 0);
	const auto with_jit = signed_copy(content, release, signed_file::WRITABLE_CODE);
	const auto allowed = signed_file::check(with_jit, keys, false);
	check("a permission given", allowed.check == signed_file::Check::VALID && allowed.permissions == signed_file::WRITABLE_CODE);
	changed = with_jit;
	changed[with_jit.size() - 96 + 20] = 0;
	check("a permission taken away after signing", signed_file::check(changed, keys, false).check
		== signed_file::Check::BAD_SIGNATURE);

	// another key's id with this key's signature: the id is signed too
	auto relabelled = signed_copy(content, stranger);
	const auto release_id = signed_file::key_id_of(release.public_key);
	std::memcpy(relabelled.data() + relabelled.size() - 96 + 24, release_id.data(), release_id.size());
	check("a signature under another key's id", signed_file::check(relabelled, keys, false).check
		== signed_file::Check::BAD_SIGNATURE);

	// signing again: the content of a signed file is its first N bytes
	const auto trailer = signed_file::trailer_of(std::span{good}.last(96), good.size());
	const std::vector<std::uint8_t> again_content(good.begin(), good.begin() + trailer->content_size);
	check("content of a signed file", again_content == content);
}

void key_file()
{
	const auto release = key_pair(1);
	const auto development = key_pair(2);
	std::string text = "# trusted keys\n\n  release\t" + hex(release.public_key) + "  \r\n";
	text += "development " + hex(development.public_key) + "\n";
	text += "release 12345\n";				// too short
	text += "other " + hex(release.public_key) + "\n";	// unknown kind
	text += "release " + hex(release.public_key).replace(0, 1, "g") + "\n";	// not hexadecimal
	text += "development " + hex(development.public_key);	// no newline at the end
	signed_file::KeyLines lines;
	const auto keys = keys_of(text, lines);
	check("key file: 3 keys", lines.keys == 3 && keys.size() == 3);
	check("key file: 3 bad lines", lines.bad_lines == 3);
	check("key file: first is release", keys.size() == 3 && keys[0].kind == signed_file::KeyKind::RELEASE
		&& keys[0].key == release.public_key && keys[0].id == signed_file::key_id_of(release.public_key));
	check("key file: second is development", keys.size() == 3 && keys[1].kind == signed_file::KeyKind::DEVELOPMENT
		&& keys[1].key == development.public_key);
	const auto id = signed_file::key_id_of(development.public_key);
	check("find_key: development accepted", signed_file::find_key(keys, id, true) != nullptr);
	check("find_key: development refused", signed_file::find_key(keys, id, false) == nullptr);
	signed_file::TrustedKey one[1];
	const auto partly = signed_file::parse_keys(text, one);
	check("key file: counts all with room for one", partly.keys == 3 && one[0].key == release.public_key);
	check("key file: empty", signed_file::parse_keys("", {}).keys == 0 && signed_file::parse_keys("", {}).bad_lines == 0);
}

} // namespace signing_test::detail

namespace signing_test::detail {

// SHA-256 against FIPS 180-4's examples and lengths around a block's end
void sha256()
{
	const auto hex_of = [](const std::string &text) {
		std::string hex(64, '0');
		qos::sha256::to_hex(qos::sha256::of({reinterpret_cast<const std::uint8_t *>(text.data()), text.size()}),
			std::span<char, 64>{hex.data(), hex.size()});
		return hex;
	};
	check("sha256: empty", hex_of("") == "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
	check("sha256: abc", hex_of("abc") == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
	check("sha256: two blocks", hex_of("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq")
		== "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1");
	check("sha256: 55 bytes", hex_of(std::string(55, 'a')) == "9f4390f8d30c2dd92ec9f095b65e2b9ae9b0a925a5258e241c9f1e910f734318");
	check("sha256: 56 bytes", hex_of(std::string(56, 'a')) == "b35439a4ac6f0948b6d6f9e3c6af0f5f590ce20f1bde7090ef7970686ec6738a");
	check("sha256: 64 bytes", hex_of(std::string(64, 'a')) == "ffe054fe7ae0cb6dc65c3af9b61d5209f439851db43d0ba5997337df154668eb");
	const std::string million(1000000, 'a');
	qos::sha256::Hasher pieces;
	for (std::size_t at = 0; at < million.size(); at += 997) {
		const auto piece = std::string_view{million}.substr(at, 997);
		pieces.add({reinterpret_cast<const std::uint8_t *>(piece.data()), piece.size()});
	}
	std::string hex(64, '0');
	qos::sha256::to_hex(pieces.finish(), std::span<char, 64>{hex.data(), hex.size()});
	check("sha256: a million a in pieces of 997", hex == "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0");
}

} // namespace signing_test::detail

int main()
{
	namespace detail = signing_test::detail;
	detail::sizes();
	detail::failures_of_checks();
	detail::key_file();
	detail::sha256();
	std::printf("signing: %d checks, %d failed\n", detail::checks, detail::failures);
	return detail::failures;
}
