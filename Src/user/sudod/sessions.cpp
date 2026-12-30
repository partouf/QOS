#include "sessions.h"
#include "allowed_keys.h"
#include "host_key.h"
#include "ssh_logins.h"
#include "user_requests.h"

#include "qos/modules/channels.h"
#include "qos/modules/programs.h"
#include "qos/modules/randomness.h"
#include "qos/runtime/clock.h"
#include "qos/runtime/print.h"

#include <libssh/libssh.h>

#include <algorithm>
#include <cstddef>

using namespace std::literals;

namespace sudod::sessions::detail {

// Absolute: the working directory is the environment group's
constexpr std::string_view ALLOWED_KEYS = "etc/sudo_allow";
constexpr std::uint32_t MOST_FAILURES = 3;	// refusals of one connection, then it is closed
constexpr std::chrono::nanoseconds REFUSAL_DELAY = 1s;
constexpr std::uint32_t PIECE = 4096;	// received at a time
constexpr std::uint32_t COMMAND_LOOK = 10;	// milliseconds between looks: a command's streams can't be waited for
constexpr std::uint32_t LOGIN_LOOK = 100;	// only whether the shell still runs

std::chrono::nanoseconds now()
{
	return qos::runtime::clock::monotonic().value_or(std::chrono::nanoseconds{0});
}

bool is_grantable(const std::uint8_t clearance)
{
	return clearance == sudo::protocol::ANY_CLEARANCE || (clearance >= programs::CLEARANCE_DAEMONS && clearance <= programs::CLEARANCE_LOWEST);
}

// A command's words for the log, between blanks
std::string words_of(const std::vector<std::string> &command)
{
	std::string text;
	for (const auto &word : command) {
		text += (text.empty() ? "" : " ") + word;
	}
	return text;
}

} // namespace sudod::sessions::detail

namespace sudod::sessions {

Session::Session(const fs::Accepted &accepted) : accepted_{accepted} {}

Session::~Session()
{
	command_.reset();	// ends it if it still runs
	login_.reset();
	static_cast<void>(fs::close_socket(accepted_.stream));
}

std::uint32_t Session::patience() const
{
	if (command_ != nullptr || refusal_at_) {
		return has_moved_ ? 0 : detail::COMMAND_LOOK;
	}
	return login_ != nullptr ? detail::LOGIN_LOOK : sockets::NO_TIME_LIMIT;
}

void Session::send(const sudo::protocol::Kind kind, const std::string_view payload)
{
	outbox_ += sudo::protocol::frame(kind, payload);
}

bool Session::receive()
{
	char buffer[detail::PIECE];
	for (;;) {
		const auto got = fs::receive(accepted_.stream, std::as_writable_bytes(std::span{buffer}));
		if (got == fs::NOT_YET) {
			return true;
		}
		if (got == 0 || got == fs::FAILED) {
			return false;
		}
		received_.append(buffer, got);
	}
}

bool Session::flush()
{
	while (!outbox_.empty()) {
		const auto sent = fs::send(accepted_.stream, std::as_bytes(std::span{outbox_.data(), outbox_.size()}));
		if (sent == fs::NOT_YET) {
			return true;
		}
		if (sent == fs::FAILED || sent == 0) {
			return false;
		}
		outbox_.erase(0, sent);
	}
	return true;
}

void Session::refuse(const std::string_view why)
{
	++failures_;
	qos::runtime::println("sudod: program {} (clearance {}) refused: {}", accepted_.program, accepted_.clearance, why);
	refusal_ = why;
	refusal_at_ = detail::now() + detail::REFUSAL_DELAY;
}

void Session::challenge(const std::string &payload)
{
	auto request = sudo::protocol::decode(payload);
	if (!request || !detail::is_grantable(request->clearance) || request->command.empty()) {
		refuse("a request sudod can't grant");
		return;
	}
	challenge_.assign(sudo::protocol::CHALLENGE_SIZE, '\0');
	if (!randomness::fill(challenge_)) {
		challenge_.clear();
		refuse("no random numbers");
		return;
	}
	request_payload_ = payload;
	request_ = std::move(request);
	send(sudo::protocol::Kind::CHALLENGE, challenge_);
}

void Session::check(const std::string &signature)
{
	if (challenge_.empty() || !request_) {
		refuse("a signature without a challenge");
		return;
	}
	const auto text = sudo::protocol::signed_text(challenge_, request_payload_);
	challenge_.clear();	// used once, whatever comes of it
	ssh_key key = nullptr;
	if (sshsig_verify(text.data(), text.size(), signature.c_str(), sudo::protocol::NAMESPACE, &key) != SSH_OK) {
		ssh_key_free(key);
		refuse("the signature doesn't match the request");
		return;
	}
	std::string why;
	const auto allowance = allowed_keys::find(detail::ALLOWED_KEYS, key, why);
	ssh_key_free(key);
	if (!allowance) {
		refuse(why);
		return;
	}
	const auto clearance = request_->clearance == sudo::protocol::ANY_CLEARANCE ? allowance->clearance : std::uint32_t{request_->clearance};
	if (clearance < allowance->clearance) {
		refuse("key " + allowance->comment + " may grant clearance " + std::to_string(allowance->clearance) + " at most, not "
			+ std::to_string(clearance));
		return;
	}
	command_ = std::make_unique<commands::Command>();
	if (!command_->start(request_->command, request_->directory, clearance, why)) {
		const auto command_exit_code = command_->exit_code_if_not_started();
		command_.reset();
		qos::runtime::println("sudod: program {} (clearance {}): key {} granted clearance {}, but: {}", accepted_.program,
			accepted_.clearance, allowance->comment, clearance, why);
		send(sudo::protocol::Kind::NOT_STARTED, sudo::protocol::encode_number(command_exit_code) + why);
		is_closing_ = true;
		return;
	}
	qos::runtime::println("sudod: program {} (clearance {}): key {} granted clearance {}: {}", accepted_.program, accepted_.clearance,
		allowance->comment, clearance, detail::words_of(request_->command));
	send(sudo::protocol::Kind::STARTED, sudo::protocol::encode_number(clearance));
}

void Session::change_user(const sudo::protocol::Frame &frame)
{
	const auto why = user_requests::carry_out(user_requests::caller(accepted_.program, accepted_.clearance), frame);
	if (!why.empty()) {
		refuse(why);
		return;
	}
	send(sudo::protocol::Kind::DONE, {});
	is_closing_ = true;
}

void Session::make_host_key()
{
	if (const auto why = host_key::make_if_missing(); !why.empty()) {
		refuse(why);
		return;
	}
	send(sudo::protocol::Kind::DONE, {});
	is_closing_ = true;
}

void Session::log_in(const sudo::protocol::Frame &frame)
{
	if (frame.kind == sudo::protocol::Kind::FIRST_LOGIN && frame.payload.empty()) {
		send(sudo::protocol::Kind::DONE, sudo::protocol::encode_number(logins::is_first() ? 1 : 0));
		is_closing_ = true;
		return;
	}
	auto login = std::make_unique<logins::Login>();
	std::string log;
	const auto why = login->start(accepted_.program, frame.kind, frame.payload, log);
	if (!why.empty()) {
		refuse(why);
		return;
	}
	qos::runtime::println("sudod: program {}: {}", accepted_.program, log);
	send(sudo::protocol::Kind::STARTED, sudo::protocol::encode_number(login->clearance()));
	login_ = std::move(login);
}

void Session::log_in_over_ssh(const std::string &payload)
{
	using Program = sudo::protocol::SshLogin::Program;
	const auto login = sudo::protocol::decode_ssh_login(payload);
	if (!login) {
		refuse("a request sudod doesn't know");
		return;
	}
	const auto name = ssh_logins::proven_user(accepted_.program, *login);
	if (!name) {
		refuse(name.error());
		return;
	}
	auto identity = identities::find(*name);
	if (!identity) {
		refuse(*name + " can't log in");
		return;
	}
	std::string why;
	if (login->terminal != sudo::protocol::NO_TERMINAL) {
		if (!channels::owns_remote(accepted_.program, static_cast<channels::Terminal>(login->terminal))) {
			refuse("not a terminal of the caller's");
			return;
		}
		identity->variables += "TERM=" + login->terminal_kind + '\0';
		auto shell = std::make_unique<logins::Login>();
		std::string log;
		why = shell->start_on(login->terminal, *identity, log);
		if (why.empty()) {
			qos::runtime::println("sudod: over SSH: {}", log);
			login_ = std::move(shell);
		}
	} else {
		std::vector<std::string> command{identity->shell};
		if (login->program == Program::SFTP) {
			command = {"/sbin/sshd", "--sftp"};
		} else if (login->program == Program::COMMAND) {
			command.insert(command.end(), {"-c", login->command});
		}
		command_ = std::make_unique<commands::Command>();
		tells_taken_ = true;
		if (command_->start_as(*identity, command, why)) {
			why.clear();
			qos::runtime::println("sudod: over SSH: {} (uid {}, clearance {}): {}", *name, identity->user.uid, identity->clearance,
				detail::words_of(command));
		} else {
			command_.reset();
		}
	}
	if (!why.empty()) {
		constexpr std::uint32_t NOT_FOUND = 127;
		qos::runtime::println("sudod: over SSH: {}: {}", *name, why);
		send(sudo::protocol::Kind::NOT_STARTED, sudo::protocol::encode_number(NOT_FOUND) + why);
		is_closing_ = true;
		return;
	}
	send(sudo::protocol::Kind::STARTED, sudo::protocol::encode_number(identity->clearance));
}

bool Session::handle(const sudo::protocol::Frame &frame)
{
	using Kind = sudo::protocol::Kind;
	if (login_ != nullptr) {
		return false;
	}
	switch (frame.kind) {
	case Kind::LOGIN:
	case Kind::FIRST_LOGIN:
		if (command_ != nullptr) {
			return false;
		}
		log_in(frame);
		return true;
	case Kind::SSH_LOGIN:
		if (command_ != nullptr) {
			return false;
		}
		log_in_over_ssh(frame.payload);
		return true;
	case Kind::REQUEST:
		if (command_ != nullptr) {
			return false;
		}
		challenge(frame.payload);
		return true;
	case Kind::SIGNATURE:
		if (command_ != nullptr) {
			return false;
		}
		check(frame.payload);
		return true;
	case Kind::PASSWORD:
	case Kind::KEY:
	case Kind::ALLOW:
	case Kind::SSH_KEYS:
		if (command_ != nullptr) {
			return false;
		}
		change_user(frame);
		return true;
	case Kind::HOST_KEY:
		if (command_ != nullptr) {
			return false;
		}
		make_host_key();
		return true;
	case Kind::INPUT:
		if (command_ != nullptr) {
			command_->add_input(frame.payload);
		}
		return true;
	case Kind::INPUT_END:
		if (command_ != nullptr) {
			command_->end_input();
		}
		return true;
	default:
		return false;
	}
}

void Session::relay()
{
	has_moved_ = false;
	if (command_ == nullptr) {
		return;
	}
	const auto room = static_cast<std::uint32_t>(fs::SOCKET_BUFFER - std::min<std::size_t>(outbox_.size(), fs::SOCKET_BUFFER));
	std::string output;
	std::string errors;
	has_moved_ = command_->relay(output, errors, room / 2);
	if (!output.empty()) {
		send(sudo::protocol::Kind::OUTPUT, output);
	}
	if (!errors.empty()) {
		send(sudo::protocol::Kind::ERRORS, errors);
	}
	if (const auto taken = command_->taken_input(); tells_taken_ && taken != 0) {
		send(sudo::protocol::Kind::TAKEN, sudo::protocol::encode_number(taken));
	}
	if (const auto code = command_->exit_code()) {
		send(sudo::protocol::Kind::EXIT, sudo::protocol::encode_number(*code));
		command_.reset();
		is_closing_ = true;
	}
}

bool Session::step()
{
	is_far_end_closed_ = is_far_end_closed_ || !receive();
	if (is_far_end_closed_) {
		return false;	// its command, if any, is ended with the session
	}
	if (refusal_at_ && detail::now() >= *refusal_at_) {
		refusal_at_.reset();
		send(sudo::protocol::Kind::REFUSED, refusal_);
		is_closing_ = failures_ >= detail::MOST_FAILURES;
	}
	while (!refusal_at_ && !is_closing_) {
		bool is_too_big = false;
		const auto frame = sudo::protocol::take_frame(received_, fs::SOCKET_BUFFER, is_too_big);
		if (is_too_big || (frame && !handle(*frame))) {
			return false;
		}
		if (!frame) {
			break;
		}
	}
	relay();
	if (login_ != nullptr) {
		if (const auto code = login_->exit_code()) {
			send(sudo::protocol::Kind::EXIT, sudo::protocol::encode_number(*code));
			login_.reset();
			is_closing_ = true;
		}
	}
	return flush() && !(is_closing_ && outbox_.empty());
}

} // namespace sudod::sessions
