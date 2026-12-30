// The pure parts of sbin/sudod and bin/passwd: a user's lines in
// etc/sudo_allow, the words of a request, password hashes
#include "accounts/password_hash.h"
#include "sudod/allowed_lines.h"
#include "sudod/passwd_lines.h"
#include "sudod/protocol.h"
#include "sudod/ssh_proof.h"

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

	const auto string = [](const std::string &s) {
		return std::string{'\0', '\0', static_cast<char>(s.size() >> 8), static_cast<char>(s.size())} + s;
	};
	const auto signed_request = string("ID") + '\x32' + string("anna") + string("ssh-connection");
	const auto plain = signed_request + string("publickey") + '\x01' + string("ssh-ed25519") + string("KEY");
	const auto proof = sudod::ssh_proof::read(plain);
	check(proof && proof->connection == "ID" && proof->name == "anna" && proof->key == "KEY", "a signed login");
	const auto with_host = signed_request + string("publickey-hostbound-v00@openssh.com") + '\x01' + string("ssh-ed25519") + string("KEY");
	check(sudod::ssh_proof::read(with_host + string("HOST")) && !sudod::ssh_proof::read(with_host), "with the server's key");
	bool is_any_cut_off = false;
	for (std::size_t size = 0; size < plain.size(); ++size) {
		is_any_cut_off = is_any_cut_off || sudod::ssh_proof::read(plain.substr(0, size)).has_value();
	}
	check(!is_any_cut_off && !sudod::ssh_proof::read(plain + "x"), "one cut off, or with more behind it");
	check(!sudod::ssh_proof::read(string("ID") + '\x32' + string("anna") + string("sudo") + string("publickey") + '\x01'
		+ string("ssh-ed25519") + string("KEY")), "signed for something else");
	const protocol::SshLogin login{std::string{"a\0b", 3}, "sig", 9, "xterm", protocol::SshLogin::Program::COMMAND, "ls"};
	const auto again = protocol::decode_ssh_login(protocol::encode(login));
	check(again && again->signed_text == login.signed_text && again->terminal == 9 && again->command == "ls"
		&& again->program == login.program, "an SSH login's request");
	check(!protocol::decode_ssh_login(protocol::encode(login) + "x") && !protocol::decode_ssh_login("abc"), "not one");
	std::printf("sudod: %d checks, %d failed\n", checks, failed);
	return failed == 0 ? 0 : 1;
}
