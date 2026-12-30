#pragma once
// What sbin/sudo and sbin/sudod say to each other over the local socket
// SOCKET (Docs/Sudo.md): frames of a kind (one byte), a length (four
// bytes, least significant first) and that many bytes. Built into both
// programs (sbin/sudo's CMakeLists.txt names these files).
//
//   sudo  -> REQUEST    the clearance (ANY_CLEARANCE: the most the key may grant),
//                       the working directory and the command's words
//   sudod -> CHALLENGE  CHALLENGE_SIZE random bytes, for this request only
//   sudo  -> SIGNATURE  an SSH signature (SSHSIG, namespace NAMESPACE) of
//                       signed_text(challenge, request)
//   sudod -> REFUSED    why (text); or STARTED, the granted clearance; or
//                       NOT_STARTED, the exit code sh would give (126 or
//                       127) and why
//   sudo  -> INPUT ..., INPUT_END
//   sudod -> OUTPUT ..., ERRORS ..., then EXIT, the exit code
//
// Or a change to a user (user_requests.h; words: encode_words), without a
// challenge: who asks is known from the connection (programs::user, its
// clearance), and proven with the user's password:
//   caller -> PASSWORD  name, current password, new password
//             KEY       name, current password, the private key file's text
//             ALLOW     name, clearance ("3") or "none"
//   sudod -> DONE, or REFUSED
//
// Or a login (logins.h), on the terminal the caller's input is:
//   caller -> LOGIN  name, password
//   sudod  -> REFUSED; or STARTED, its clearance, and once the shell ended EXIT, its
//             exit code. The connection closed first: the shell is ended
// While nobody can log in (no user but root has a password), whoever is at
// the machine makes the first user:
//   caller -> FIRST_LOGIN  nothing: whether that is so
//   sudod  -> DONE, 1 or 0
//   caller -> FIRST_LOGIN  name, password: makes the user (or gives one without a
//             password this one), then as LOGIN
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace sudo::protocol {

constexpr std::string_view SOCKET = "sudod";
constexpr const char *NAMESPACE = "qos-sudo";
constexpr std::uint32_t CHALLENGE_SIZE = 32;
constexpr std::uint8_t ANY_CLEARANCE = 0xFF;

enum class Kind : std::uint8_t {
	REQUEST = 1,
	CHALLENGE,
	SIGNATURE,
	REFUSED,
	STARTED,
	INPUT,
	INPUT_END,
	OUTPUT,
	ERRORS,
	EXIT,
	NOT_STARTED,	// granted, but the program couldn't be started: sh's exit code for that (126, 127), then why
	PASSWORD,
	KEY,
	ALLOW,
	DONE,
	LOGIN,
	FIRST_LOGIN,
};

struct Frame {
	Kind kind;
	std::string payload;
};

struct Request {
	std::uint8_t clearance;	// 2 .. 9, or ANY_CLEARANCE
	std::string directory;	// the caller's working directory, absolute
	std::vector<std::string> command;	// the program, then its arguments: run as they are, no shell
};

// The bytes of one frame
std::string frame(Kind kind, std::string_view payload);

// The oldest whole frame in received, taken out of it; nullopt if none is
// whole yet. is_too_big: a frame announced longer than most_bytes (the
// other side can't be talking this protocol).
std::optional<Frame> take_frame(std::string &received, std::uint32_t most_bytes, bool &is_too_big);

std::string encode(const Request &request);
std::optional<Request> decode(std::string_view payload);

// Words, each ended with a '\0' (none may hold one)
std::string encode_words(const std::vector<std::string> &words);
std::optional<std::vector<std::string>> decode_words(std::string_view payload);

// What sudo signs and sudod verifies: the challenge bound to the request
std::string signed_text(std::string_view challenge, std::string_view request_payload);

std::string encode_number(std::uint32_t number);
std::optional<std::uint32_t> decode_number(std::string_view payload);

} // namespace sudo::protocol
