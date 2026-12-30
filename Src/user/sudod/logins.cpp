#include "logins.h"
#include "passwd_lines.h"

#include "../accounts/changes.h"
#include "../accounts/home.h"
#include "../accounts/password_hash.h"

#include "qos/modules/channels.h"
#include "qos/modules/fs.h"
#include "qos/modules/programs.h"
#include "qos/modules/userenv.h"
#include "qos/runtime/paths.h"
#include "qos/runtime/print.h"
#include "qos/runtime/program.h"
#include "qos/runtime/programs.h"

#include <algorithm>
#include <string_view>
#include <vector>

extern "C" char **environ;

namespace sudod::logins::detail {

constexpr std::string_view USERS = "etc/passwd";
constexpr std::uint32_t REST = 1000;	// microseconds
constexpr std::uint32_t MOST_RESTS = 2000;	// for a shell to take its environment

std::vector<std::uint32_t> logged_in;	// a uid per shell

bool is_password_of(const std::string_view password, const userenv::User *user)
{
	namespace hash = accounts::password_hash;
	const auto stored = user != nullptr ? accounts::text_of(user->uid, userenv::UserText::PASSWORD) : std::string{};
	const bool has_one = stored.starts_with(hash::START);
	return hash::fits(password, has_one ? std::string_view{stored} : hash::nobodys()) && has_one;
}

qos::runtime::User identity_of(const userenv::User &user)
{
	qos::runtime::User identity{user.uid, user.gid, {}};
	for (std::uint32_t i = 1;; ++i) {
		const auto gid = userenv::group_of_user(user.uid, i);
		if (gid == userenv::NO_ID) {
			return identity;
		}
		identity.groups.push_back(gid);
	}
}

// sudod's own variables (the system's: PATH, TERM, ...) with the user's
std::string variables_for(const std::string &name, const std::string &home, const std::string &shell)
{
	std::string variables;
	for (char **variable = environ; variable != nullptr && *variable != nullptr; ++variable) {
		variables += *variable;
		variables += '\0';
	}
	for (const auto &variable : {"HOME=" + home, "SHELL=" + shell, "USER=" + name, "LOGNAME=" + name}) {	// of two the last counts
		variables += variable;
		variables += '\0';
	}
	return variables;
}

bool is_directory(const std::string &path)
{
	const auto fs_path = qos::runtime::paths::fs_path(path);
	fs::Entry entry{};
	return fs_path.empty() || (fs::status(fs_path, entry) && entry.type == fs::Type::DIRECTORY);
}

// Whether the program took the environment offered, which it does first thing
bool has_taken_environment(const std::uint32_t program)
{
	for (std::uint32_t i = 0; i < MOST_RESTS && userenv::is_offered(); ++i) {
		if (qos::runtime::status(program).status != qos::run::Status::RUNNING) {
			break;
		}
		qos::runtime::rest(REST);
	}
	return !userenv::withdraw();
}

// The first user, with this password and a home. Why not, else empty
std::string make_first(const std::string &name, const std::string &password)
{
	if (!is_first()) {
		return "there is a user who can log in already";
	}
	if (password.empty()) {
		return "an empty password";
	}
	const auto hash = accounts::password_hash::make(password);
	if (!hash) {
		return "no randomness or no memory";
	}
	userenv::User user{};
	if (!userenv::find_user(name, user)) {
		if (const auto made = userenv::add_user(name, userenv::NO_ID, userenv::NO_ID); made != userenv::AccountChange::DONE) {
			return name + ": " + accounts::describe(made);
		}
		if (!userenv::find_user(name, user)) {
			return name + ": made, but not found in etc/passwd";
		}
	} else if (userenv::login_clearance(user.uid) == userenv::NO_CLEARANCE
		|| accounts::text_of(user.uid, userenv::UserText::SHELL).empty()) {
		return name + " is the system's: another name";
	}
	const auto home = accounts::text_of(user.uid, userenv::UserText::HOME);
	if (const auto why = accounts::make_home(home); !why.empty()) {
		qos::runtime::println("sudod: no home {} for {}: {}", home, name, why);	// it starts in /
	}
	const auto set = userenv::set_user_text(user.uid, userenv::UserText::PASSWORD, *hash);
	return set == userenv::AccountChange::DONE ? std::string{} : name + ": " + accounts::describe(set);
}

} // namespace sudod::logins::detail

namespace sudod::logins {

bool is_first()
{
	std::string text(fs::size(detail::USERS), '\0');
	return !text.empty() && fs::read(detail::USERS, 0, text) == text.size() && !passwd_lines::has_login(text);
}

Login::~Login()
{
	if (shell_) {
		static_cast<void>(qos::runtime::end(*shell_));
		end_left_behind();
	}
}

std::string Login::start(const std::uint32_t caller, const sudo::protocol::Kind kind, const std::string &payload, std::string &log)
{
	const auto words = sudo::protocol::decode_words(payload);
	if (!words || words->size() != 2) {
		return "a request sudod doesn't know";
	}
	const auto terminal = channels::input_of(caller);
	if (terminal == channels::NOT_A_TERMINAL || static_cast<std::uint32_t>(terminal) >= channels::TERMINALS) {
		return "only on one of the machine's own terminals";
	}
	const auto &name = words->front();
	if (kind == sudo::protocol::Kind::FIRST_LOGIN) {
		if (auto why = detail::make_first(name, words->back()); !why.empty()) {
			return why;
		}
		qos::runtime::println("sudod: program {} made the first user, {}", caller, name);
	}
	userenv::User user{};
	const bool is_there = userenv::find_user(name, user);
	const bool fits = detail::is_password_of(words->back(), is_there ? &user : nullptr);
	const auto clearance = is_there ? userenv::login_clearance(user.uid) : userenv::NO_CLEARANCE;
	if (!fits || clearance == userenv::NO_CLEARANCE) {
		return "wrong name or password";
	}
	const auto home = accounts::text_of(user.uid, userenv::UserText::HOME);
	const auto shell = accounts::text_of(user.uid, userenv::UserText::SHELL);
	if (shell.empty()) {
		return "no shell for " + name + " in etc/passwd";
	}
	if (!userenv::offer(detail::variables_for(name, home, shell), detail::is_directory(home) ? home : "/")) {
		return "no environment for the shell";
	}
	const auto started = qos::runtime::run_as(detail::identity_of(user), qos::runtime::paths::fs_path(shell), {},
		qos::run::Sharing::ALLOWED, {.terminal = static_cast<std::uint32_t>(terminal)}, clearance);
	if (!started) {
		userenv::withdraw();
		return shell + ": " + std::string{qos::runtime::describe(started.error())};
	}
	if (!detail::has_taken_environment(*started)) {	// it would go on in sudod's
		static_cast<void>(qos::runtime::end(*started));
		return shell + ": didn't start as a QOS program does";
	}
	shell_ = *started;
	uid_ = user.uid;
	clearance_ = clearance;
	detail::logged_in.push_back(uid_);
	log = name + " logged in on terminal " + std::to_string(static_cast<std::uint32_t>(terminal)) + " (uid " + std::to_string(uid_)
		+ ", clearance " + std::to_string(clearance) + ")";
	return {};
}

std::optional<std::uint32_t> Login::exit_code()
{
	const auto now = qos::runtime::status(*shell_);
	if (now.status == qos::run::Status::RUNNING) {
		return std::nullopt;
	}
	shell_.reset();
	end_left_behind();
	return now.status == qos::run::Status::ENDED ? now.exit_code : 1;
}

void Login::end_left_behind()
{
	auto &all = detail::logged_in;
	if (const auto one = std::ranges::find(all, uid_); one != all.end()) {
		all.erase(one);
	}
	if (std::ranges::contains(all, uid_)) {
		return;	// logged in elsewhere too: whose it is can't be told
	}
	for (std::uint32_t place = 0; place < programs::places(); ++place) {
		programs::Info info{};
		programs::User user{};
		if (programs::info(place, info) && info.state == programs::INFO_RUNNING && programs::user(info.number, user)
			&& user.uid == uid_) {
			static_cast<void>(qos::runtime::end(info.number));
		}
	}
}

} // namespace sudod::logins
