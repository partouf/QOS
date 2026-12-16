// smb: files on a Windows or Samba server (SMB 2 and 3, libsmb2)
//   smb [OPTIONS] shares //SERVER
//   smb [OPTIONS] ls //SERVER/SHARE[/DIRECTORY]
//   smb [OPTIONS] get //SERVER/SHARE/FILE [LOCAL]
//   smb [OPTIONS] put LOCAL //SERVER/SHARE[/FILE]
// SERVER is [USER@]NAME[:PORT], and smb://SERVER does as well; LOCAL "-" is the standard output or input;
// without LOCAL get takes the file's name, in the working directory, and
// put into a share's root keeps it too.
//   -u USER      who to be (or USER@ in the place); without one, a guest
//   -d DOMAIN
//   -A FILE      user, password and domain from a file ("username = ...")
//   -e           encrypted (SMB 3), or not at all
// The password is asked for, unless -A gave one: never an argument, which
// the list of programs shows. Exits with 0, 1 if it failed, 2 for wrong
// arguments.
#include "connection.h"
#include "credentials.h"
#include "listing.h"
#include "places.h"
#include "transfer.h"

#include "qos/runtime/print.h"
#include "qos/runtime/stream.h"

#include <errno.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace smb::detail {

constexpr int FAILED = 1;
constexpr int WRONG_ARGUMENTS = 2;

int usage()
{
	qos::runtime::println(qos::runtime::stream::err(),
		"usage: smb [-u USER] [-d DOMAIN] [-A FILE] [-e] COMMAND\n"
		"  shares //SERVER\n"
		"  ls     //SERVER/SHARE[/DIRECTORY]\n"
		"  get    //SERVER/SHARE/FILE [LOCAL]\n"
		"  put    LOCAL //SERVER/SHARE[/FILE]");
	return WRONG_ARGUMENTS;
}

int fail(const std::string_view why)
{
	qos::runtime::println(qos::runtime::stream::err(), "smb: {}", why);
	return FAILED;
}

struct Options {
	std::string user;
	std::string domain;
	std::string file;
	bool is_encrypted = false;
};

// Who to be at place; nullopt after a message
std::optional<Credentials> credentials_for(const Place &place, const Options &options)
{
	Credentials credentials;
	if (!options.file.empty()) {
		const auto read = read_credentials(options.file);
		if (!read) {
			fail(options.file + ": " + strerror(errno));
			return std::nullopt;
		}
		credentials = *read;
	}
	if (!options.domain.empty()) {
		credentials.domain = options.domain;
	}
	const auto &user = !options.user.empty() ? options.user : place.user;
	if (!user.empty()) {
		credentials.user = user;
	}
	if (!credentials.user.empty() && credentials.password.empty()) {
		auto password = ask_password(credentials.user);
		if (!password) {
			fail("no password: no terminal to ask at (-A FILE)");
			return std::nullopt;
		}
		credentials.password = std::move(*password);
	}
	return credentials;
}

std::uint64_t milliseconds_now()
{
	timespec now{};
	clock_gettime(CLOCK_MONOTONIC, &now);
	return static_cast<std::uint64_t>(now.tv_sec) * 1000 + static_cast<std::uint64_t>(now.tv_nsec) / 1000000;
}

int report(const std::expected<std::uint64_t, std::string> &copied, const std::uint64_t start)
{
	if (!copied) {
		return fail(copied.error());
	}
	const auto time = milliseconds_now() - start;
	qos::runtime::println(qos::runtime::stream::err(), "{} bytes in {} ms, {} KB/s", *copied, time,
		*copied * 1000 / 1024 / (time != 0 ? time : 1));
	return 0;
}

int run(const std::string_view command, const std::span<char *const> arguments, const Options &options)
{
	const bool is_put = command == "put";
	const bool is_get = command == "get";
	const bool is_shares = command == "shares";
	if (!is_put && !is_get && !is_shares && command != "ls") {
		return usage();
	}
	const std::size_t place_at = is_put ? 1 : 0;
	if (arguments.size() <= place_at || arguments.size() > (is_put || is_get ? 2u : 1u)) {
		return usage();
	}
	auto place = parse_place(arguments[place_at]);
	if (!place || place->share.empty() != is_shares || (is_get && place->path.empty())) {
		return usage();
	}
	if (is_put && place->path.empty()) {
		place->path = name_of(arguments[0]);
		if (place->path.empty() || place->path == "-") {
			return usage();
		}
	}
	const auto credentials = credentials_for(*place, options);
	if (!credentials) {
		return FAILED;
	}
	Connection connection;
	if (!connection.open(place->server, is_shares ? LISTING_SHARE : std::string_view{place->share}, *credentials,
			options.is_encrypted)) {
		return fail(place->server + ": " + connection.error());
	}
	if (is_shares) {
		return list_shares(connection) ? 0 : fail(connection.error());
	}
	const auto start = milliseconds_now();
	if (is_get) {
		return report(get(connection, place->path, arguments.size() > 1 ? arguments[1] : std::string{name_of(place->path)}), start);
	}
	if (is_put) {
		return report(put(connection, arguments[0], place->path), start);
	}
	return list_directory(connection, place->path) ? 0 : fail(place->path + ": " + connection.error());
}

} // namespace smb::detail

int main(int argc, char **argv)
{
	smb::detail::Options options;
	for (int option; (option = getopt(argc, argv, "+u:d:A:e")) != -1;) {
		switch (option) {
		case 'u': options.user = optarg; break;
		case 'd': options.domain = optarg; break;
		case 'A': options.file = optarg; break;
		case 'e': options.is_encrypted = true; break;
		default: return smb::detail::usage();
		}
	}
	if (optind >= argc) {
		return smb::detail::usage();
	}
	return smb::detail::run(argv[optind], {argv + optind + 1, static_cast<std::size_t>(argc - optind - 1)}, options);
}
