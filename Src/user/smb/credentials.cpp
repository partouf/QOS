#include "credentials.h"

#include <errno.h>
#include <stdio.h>
#include <termios.h>
#include <unistd.h>

#include <memory>
#include <string_view>

namespace smb::credentials::detail {

struct FileClose {
	void operator()(FILE *file) const { fclose(file); }
};

std::string_view trimmed(std::string_view text)
{
	constexpr std::string_view SPACES = " \t\r\n";
	const auto first = text.find_first_not_of(SPACES);
	return first == std::string_view::npos ? std::string_view{} : text.substr(first, text.find_last_not_of(SPACES) - first + 1);
}

} // namespace smb::credentials::detail

namespace smb {

std::optional<Credentials> read_credentials(const std::string &path)
{
	namespace detail = credentials::detail;
	const std::unique_ptr<FILE, detail::FileClose> file{fopen(path.c_str(), "r")};
	if (!file) {
		return std::nullopt;
	}
	Credentials credentials;
	char buffer[512];
	while (fgets(buffer, sizeof(buffer), file.get()) != nullptr) {
		const std::string_view line{buffer};
		const auto equals = line.find('=');
		if (equals == std::string_view::npos) {
			continue;
		}
		const auto key = detail::trimmed(line.substr(0, equals));
		const auto value = detail::trimmed(line.substr(equals + 1));
		if (key == "username" || key == "user") {
			credentials.user = value;
		} else if (key == "password") {
			credentials.password = value;
		} else if (key == "domain") {
			credentials.domain = value;
		}
	}
	return credentials;
}

std::optional<std::string> ask_password(const std::string &user)
{
	termios shown;
	if (tcgetattr(STDIN_FILENO, &shown) != 0) {
		return std::nullopt;
	}
	fprintf(stderr, "Password of %s: ", user.c_str());
	fflush(stderr);
	auto hidden = shown;
	hidden.c_lflag &= ~static_cast<tcflag_t>(ICANON | ECHO);	// QOS's lines are always echoed: a key at a time
	tcsetattr(STDIN_FILENO, TCSANOW, &hidden);
	std::string password;
	char key = 0;
	bool is_done = false;
	while (read(STDIN_FILENO, &key, 1) == 1) {
		if (key == '\n' || key == '\r') {
			is_done = true;
			break;
		}
		if (key == '\x03') {	// Ctrl+C
			break;
		}
		if (key == '\b' || key == '\x7F') {
			if (!password.empty()) {
				password.pop_back();
			}
		} else {
			password += key;
		}
	}
	tcsetattr(STDIN_FILENO, TCSANOW, &shown);
	fputc('\n', stderr);
	return is_done ? std::optional{password} : std::nullopt;
}

} // namespace smb
