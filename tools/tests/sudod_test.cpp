// The pure parts of sbin/sudod and bin/passwd: a user's lines in
// etc/sudo_allow, the words of a request, password hashes
#include "accounts/password_hash.h"
#include "sudod/allowed_lines.h"
#include "sudod/passwd_lines.h"
#include "sudod/protocol.h"

#include "qos/modules/randomness.h"

#include <cstdio>
#include <string>

namespace {
int checks = 0;
int failed = 0;
void check(const bool passed, const char *what)
{
	++checks;
	if (!passed) {
		++failed;
		std::printf("FAILED: %s\n", what);
	}
}
} // namespace

bool randomness::fill(const std::span<char> out)
{
	for (std::size_t i = 0; i < out.size(); ++i) {
		out[i] = static_cast<char>(i * 37 + 200);
	}
	return true;
}

int main()
{
	namespace lines = sudod::allowed_lines;
	const std::string system = "# keys\n3 ssh-ed25519 AAAA sudokey\n";
	auto text = lines::with(system, "anna", 3, "ssh-ed25519 BBBB");
	check(text == system + "3 ssh-ed25519 BBBB user:anna\n", "a line added");
	check(lines::granted_to(text, "anna") == 3u && !lines::granted_to(text, "ann") && !lines::granted_to(text, "nna"), "whose line");
	check(!lines::granted_to(text, "sudokey"), "the system's key is no user's");
	check(lines::has_key(text, "anna", "ssh-ed25519 BBBB") && !lines::has_key(text, "anna", "ssh-ed25519 BBB"), "its key");
	text = lines::with(text, "anna", 4, "ssh-ed25519 CCCC");
	check(text == system + "4 ssh-ed25519 CCCC user:anna\n", "a line replaced");
	check(lines::without(text, "anna") == system, "a line removed");
	check(lines::with("3 k v x", "b", 5, "t k") == "3 k v x\n5 t k user:b\n", "a last line without its end");

	namespace protocol = sudo::protocol;
	const std::vector<std::string> words{"anna", "", "a b\nc"};
	check(protocol::decode_words(protocol::encode_words(words)) == words, "words, an empty one too");
	check(!protocol::decode_words("anna"), "a word without its end");
	const protocol::Request request{3, "/data", {"ls", "", "-l"}};
	const auto decoded = protocol::decode(protocol::encode(request));
	check(decoded && decoded->clearance == 3 && decoded->directory == "/data" && decoded->command == request.command, "a request");
	check(!protocol::decode(protocol::encode({3, "/", {}})), "a request without a command");

	namespace hash = accounts::password_hash;
	const auto stored = hash::make("correct horse");
	check(stored && stored->starts_with("$argon2id$v=19$m=19456,t=2,p=1$"), "a hash");
	check(hash::fits("correct horse", *stored) && !hash::fits("correct hors", *stored) && !hash::fits("", *stored), "which password fits");
	check(!hash::fits("", "x") && !hash::fits("x", "x") && !hash::fits("", ""), "nothing fits no password");
	check(!hash::fits("correct horse", stored->substr(0, stored->size() - 1)), "a hash cut off");
	check(!hash::fits("", hash::nobodys()) && hash::nobodys().size() == stored->size(), "nobody's");

	const auto has_login = sudod::passwd_lines::has_login;
	const std::string none = "root:x:0:0:root:/:/bin/sh\nnobody:x:65534:65534:nobody:/:\n";
	check(!has_login("") && !has_login(none) && !has_login(none + "anna:x:1000:1000::/:/bin/sh\n"), "nobody has a password");
	check(!has_login("root:" + *stored + ":0:0:root:/:/bin/sh\nbob:" + *stored + ":1001:0::/:/bin/sh\n"), "root's and gid 0's don't count");
	check(has_login(none + "anna:" + *stored + ":1000:1000::/:/bin/sh"), "a user with a password");
	std::printf("sudod: %d checks, %d failed\n", checks, failed);
	return failed == 0 ? 0 : 1;
}
