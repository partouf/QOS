// The BinDist client on libcurl (see client.h)
#include "bindist/client.h"
#include "bindist/responses.h"
#include "bindist/sha256.h"

#include "qos/modules/fs.h"

#include <curl/curl.h>

#include <algorithm>
#include <cstdint>
#include <set>
#include <span>
#include <utility>

namespace bindist::detail {

// What libcurl calls with each piece of an answer
using WriteFunction = std::size_t (*)(char *data, std::size_t size, std::size_t count, void *destination);

constexpr std::string_view USER_AGENT = "qos-bindist/1";
// BinDist's functions start slowly when nobody used them for a while: ask again
constexpr long CONNECT_SECONDS = 10;
constexpr long ANSWER_SECONDS = 10;
constexpr int ATTEMPTS = 4;
constexpr long SLOWEST_BYTES_PER_SECOND = 1;
constexpr long SLOW_SECONDS = 60;	// below that rate for so long: given up
constexpr long MOST_REDIRECTS = 5;
constexpr std::uint32_t PAGE_LIMIT = 100;	// the API's largest page
constexpr std::size_t WRITE_PIECE = 256 * 1024;	// bytes gathered before a write to the disk

void initialise_curl_once()
{
	static const bool is_initialised = curl_global_init(CURL_GLOBAL_DEFAULT) == CURLE_OK;
	static_cast<void>(is_initialised);
}

Error network_error(const CURLcode code, const char *detail)
{
	std::string message{curl_easy_strerror(code)};
	if (detail != nullptr && detail[0] != '\0') {
		message += ": ";
		message += detail;
	}
	return Error{ErrorKind::NETWORK, std::move(message)};
}

// The request made again while nothing of an answer came in time
template <typename HasArrived>
CURLcode perform_until_answered(CURL *const handle, HasArrived has_arrived)
{
	auto code = curl_easy_perform(handle);
	for (int attempt = 1; attempt < ATTEMPTS && code == CURLE_OPERATION_TIMEDOUT && !has_arrived(); ++attempt) {
		code = curl_easy_perform(handle);
	}
	return code;
}

std::size_t append_to_text(char *data, const std::size_t size, const std::size_t count, void *destination)
{
	static_cast<std::string *>(destination)->append(data, size * count);
	return size * count;
}

// A text as a JSON string, quotes included
std::string json_string(const std::string_view text)
{
	constexpr std::string_view HEX_DIGITS = "0123456789abcdef";
	std::string quoted = "\"";
	for (const char c : text) {
		const auto byte = static_cast<unsigned char>(c);
		if (c == '"' || c == '\\') {
			quoted += '\\';
			quoted += c;
		} else if (byte < 0x20) {
			quoted += "\\u00";
			quoted += HEX_DIGITS[byte >> 4];
			quoted += HEX_DIGITS[byte & 0xF];
		} else {
			quoted += c;
		}
	}
	return quoted + '"';
}

bool has_every_tag(const Application &application, const std::span<const std::string> tags)
{
	return std::ranges::all_of(tags, [&application](const std::string &tag) {
		return std::ranges::find(application.tags, tag) != application.tags.end();
	});
}

// Where a download goes as it arrives: a file (written in pieces of
// WRITE_PIECE) or memory, hashed on the way, stopped past limit
struct Arrival {
	Arrival(const std::string_view path, const std::uint64_t limit)
		: path{path}, limit{limit}
	{
	}

	std::string_view path;	// empty: into memory
	std::uint64_t limit;
	std::string bytes;	// what isn't written yet (a file), or everything (memory)
	std::uint64_t size = 0;
	std::uint64_t written = 0;
	bool is_too_big = false;
	bool is_unwritable = false;
	Sha256 digest;

	bool write_pending()
	{
		std::size_t done = 0;
		while (done < bytes.size()) {
			const auto piece = std::span<const char>{bytes}.subspan(done);
			const auto count = fs::write(path, written, piece);
			if (count == 0 || count == fs::FAILED) {
				is_unwritable = true;
				return false;
			}
			written += count;
			done += count;
		}
		bytes.clear();
		return true;
	}
};

std::size_t receive(char *data, const std::size_t size, const std::size_t count, void *destination)
{
	auto &arrival = *static_cast<Arrival *>(destination);
	const std::size_t length = size * count;
	if (arrival.size + length > arrival.limit) {
		arrival.is_too_big = true;
		return 0;
	}
	arrival.size += length;
	if (!arrival.digest.add(std::string_view{data, length})) {
		return 0;
	}
	arrival.bytes.append(data, length);
	if (!arrival.path.empty() && arrival.bytes.size() >= WRITE_PIECE && !arrival.write_pending()) {
		return 0;
	}
	return length;
}

} // namespace bindist::detail

namespace bindist {

struct Client::Connection {
	CURL *handle = nullptr;
	curl_slist *api_headers = nullptr;
	curl_slist *json_headers = nullptr;
	char error_detail[CURL_ERROR_SIZE] = {};

	~Connection()
	{
		curl_slist_free_all(api_headers);
		curl_slist_free_all(json_headers);
		if (handle != nullptr) {
			curl_easy_cleanup(handle);
		}
	}

	// The settings every request has
	void prepare(const Settings &settings)
	{
		curl_easy_reset(handle);
		error_detail[0] = '\0';
		curl_easy_setopt(handle, CURLOPT_ERRORBUFFER, error_detail);
		curl_easy_setopt(handle, CURLOPT_USERAGENT, detail::USER_AGENT.data());
		curl_easy_setopt(handle, CURLOPT_CONNECTTIMEOUT, detail::CONNECT_SECONDS);
		curl_easy_setopt(handle, CURLOPT_LOW_SPEED_LIMIT, detail::SLOWEST_BYTES_PER_SECOND);
		curl_easy_setopt(handle, CURLOPT_LOW_SPEED_TIME, detail::SLOW_SECONDS);
		curl_easy_setopt(handle, CURLOPT_NOSIGNAL, 1L);
		if (!settings.ca_file.empty()) {
			curl_easy_setopt(handle, CURLOPT_CAINFO, settings.ca_file.c_str());
		}
	}

	// libcurl's escaping of text for a URL's query
	std::string escaped(const std::string_view text)
	{
		char *escaped_text = curl_easy_escape(handle, text.data(), static_cast<int>(text.size()));
		if (escaped_text == nullptr) {
			return {};
		}
		std::string result{escaped_text};
		curl_free(escaped_text);
		return result;
	}
};

Result<Settings> read_settings(const std::string_view path)
{
	const auto size = fs::size(path);
	if (size == fs::NO_SIZE) {
		return std::unexpected(Error{ErrorKind::SETTINGS, std::string{path} + ": no such file"});
	}
	std::string text(size, '\0');
	std::uint64_t done = 0;
	while (done < size) {
		const auto got = fs::read(path, done, std::span<char>{text}.subspan(done));
		if (got == 0 || got == fs::FAILED) {
			return std::unexpected(Error{ErrorKind::SETTINGS, std::string{path} + ": can't be read"});
		}
		done += got;
	}
	auto settings = parse_settings(text);
	if (!settings) {
		auto error = settings.error();
		error.message = std::string{path} + ": " + error.message;
		return std::unexpected(std::move(error));
	}
	return settings;
}

Client::Client(Settings settings)
	: settings_{std::move(settings)}, connection_{std::make_unique<Connection>()}
{
	detail::initialise_curl_once();
	connection_->handle = curl_easy_init();
	const auto authorisation = "Authorization: Bearer " + settings_.key;
	connection_->api_headers = curl_slist_append(connection_->api_headers, authorisation.c_str());
	connection_->api_headers = curl_slist_append(connection_->api_headers, "Accept: application/json");
	if (!settings_.channel.empty()) {
		const auto channel = "X-Channel: " + settings_.channel;
		connection_->api_headers = curl_slist_append(connection_->api_headers, channel.c_str());
	}
	connection_->json_headers = curl_slist_append(nullptr, authorisation.c_str());
	connection_->json_headers = curl_slist_append(connection_->json_headers, "Accept: application/json");
	connection_->json_headers = curl_slist_append(connection_->json_headers, "Content-Type: application/json");
	if (!settings_.channel.empty()) {
		const auto channel = "X-Channel: " + settings_.channel;
		connection_->json_headers = curl_slist_append(connection_->json_headers, channel.c_str());
	}
}

Client::~Client() = default;

Result<std::string> Client::call(const std::string_view method, const std::string_view path_and_query,
	const std::string_view body)
{
	auto &connection = *connection_;
	if (connection.handle == nullptr || connection.api_headers == nullptr || connection.json_headers == nullptr) {
		return std::unexpected(Error{ErrorKind::NETWORK, "libcurl couldn't be started"});
	}
	connection.prepare(settings_);
	const auto url = settings_.url + std::string{path_and_query};
	std::string answer;
	const detail::WriteFunction write = detail::append_to_text;
	curl_easy_setopt(connection.handle, CURLOPT_URL, url.c_str());
	curl_easy_setopt(connection.handle, CURLOPT_WRITEFUNCTION, write);
	curl_easy_setopt(connection.handle, CURLOPT_WRITEDATA, &answer);
	const bool may_repeat = method == std::string_view{"GET"};
	if (may_repeat) {
		curl_easy_setopt(connection.handle, CURLOPT_LOW_SPEED_TIME, detail::ANSWER_SECONDS);
		curl_easy_setopt(connection.handle, CURLOPT_HTTPGET, 1L);
		curl_easy_setopt(connection.handle, CURLOPT_HTTPHEADER, connection.api_headers);
	} else {
		curl_easy_setopt(connection.handle, CURLOPT_HTTPHEADER, connection.json_headers);
		curl_easy_setopt(connection.handle, CURLOPT_CUSTOMREQUEST, std::string{method}.c_str());
		curl_easy_setopt(connection.handle, CURLOPT_POSTFIELDSIZE_LARGE, static_cast<curl_off_t>(body.size()));
		curl_easy_setopt(connection.handle, CURLOPT_COPYPOSTFIELDS, std::string{body}.c_str());
	}
	const auto code = detail::perform_until_answered(connection.handle, [&] { return !may_repeat || !answer.empty(); });
	if (code != CURLE_OK) {
		return std::unexpected(detail::network_error(code, connection.error_detail));
	}
	long status = 0;
	curl_easy_getinfo(connection.handle, CURLINFO_RESPONSE_CODE, &status);
	if (status >= 400) {
		return std::unexpected(responses::service_error(std::move(answer), status));
	}
	return answer;
}

Result<std::vector<Application>> Client::applications(const ApplicationQuery &query)
{
	std::vector<Application> found;
	std::set<std::string> cursors_seen;
	std::optional<std::string> cursor;
	std::uint32_t page = 1;
	for (;;) {
		std::string request = "/applications?limit=" + std::to_string(detail::PAGE_LIMIT);
		if (!query.tags.empty()) {
			// the documentation's "tag" and the server's "tags" (any of a list): one tag, so both mean the same
			const auto tag = connection_->escaped(query.tags.front());
			request += "&tag=" + tag + "&tags=" + tag;
		}
		if (!query.search.empty()) {
			request += "&search=" + connection_->escaped(query.search);
		}
		if (cursor) {
			request += "&cursor=" + connection_->escaped(*cursor);
		} else if (page > 1) {
			request += "&page=" + std::to_string(page);
		}
		auto answer = call("GET", request, {});
		if (!answer) {
			return std::unexpected(answer.error());
		}
		auto this_page = responses::applications(std::move(*answer), page);
		if (!this_page) {
			return std::unexpected(this_page.error());
		}
		for (auto &application : this_page->applications) {
			if (detail::has_every_tag(application, query.tags)) {
				found.push_back(std::move(application));
			}
		}
		if (this_page->next_cursor && cursors_seen.insert(*this_page->next_cursor).second) {
			cursor = this_page->next_cursor;
		} else if (!this_page->next_cursor && this_page->next_page && *this_page->next_page > page) {
			cursor.reset();
			page = *this_page->next_page;
		} else {
			return found;
		}
	}
}

Result<Application> Client::application(const std::string_view id)
{
	auto answer = call("GET", "/applications/" + connection_->escaped(id), {});
	if (!answer) {
		return std::unexpected(answer.error());
	}
	return responses::application(std::move(*answer));
}

Result<std::vector<Version>> Client::versions(const std::string_view application_id)
{
	auto answer = call("GET", "/applications/" + connection_->escaped(application_id) + "/versions", {});
	if (!answer) {
		return std::unexpected(answer.error());
	}
	return responses::versions(std::move(*answer));
}

Result<std::vector<VersionFile>> Client::files(const std::string_view application_id, const std::string_view version)
{
	auto answer = call("GET", "/applications/" + connection_->escaped(application_id) + "/versions/"
		+ connection_->escaped(version) + "/files", {});
	if (!answer) {
		return std::unexpected(answer.error());
	}
	return responses::files(std::move(*answer));
}

Result<DownloadLink> Client::download_link(const std::string_view application_id, const std::string_view version,
	const std::string_view file_id)
{
	std::string request = "/downloads/url?applicationId=" + connection_->escaped(application_id)
		+ "&version=" + connection_->escaped(version);
	if (!file_id.empty()) {
		request += "&fileId=" + connection_->escaped(file_id);
	}
	auto answer = call("GET", request, {});
	if (!answer) {
		return std::unexpected(answer.error());
	}
	return responses::download_link(std::move(*answer));
}

Result<ShareLink> Client::share_link(const std::string_view application_id, const std::string_view version,
	const std::string_view file_id, const std::uint32_t minutes)
{
	std::string body = "{\"applicationId\":" + detail::json_string(application_id)
		+ ",\"version\":" + detail::json_string(version);
	if (!file_id.empty()) {
		body += ",\"fileId\":" + detail::json_string(file_id);
	}
	body += ",\"expiresInMinutes\":" + std::to_string(minutes) + "}";
	auto answer = call("POST", "/downloads/share", body);
	if (!answer) {
		return std::unexpected(answer.error());
	}
	return responses::share_link(std::move(*answer));
}

Result<Downloaded> Client::download(const std::string_view url, const std::string_view path, const Expected &expected)
{
	const auto fails = [path](Error error) -> Result<Downloaded> {
		static_cast<void>(fs::remove(path));
		return std::unexpected(std::move(error));
	};
	const std::uint64_t limit = expected.size.value_or(fs::NO_SIZE - 1);
	if (fs::exists(path) && !fs::remove(path)) {
		return std::unexpected(Error{ErrorKind::FILE, std::string{path} + ": can't be replaced"});
	}
	if (!fs::create(path)) {
		return std::unexpected(Error{ErrorKind::FILE, std::string{path} + ": can't be made"});
	}
	auto &connection = *connection_;
	if (connection.handle == nullptr) {
		return fails(Error{ErrorKind::NETWORK, "libcurl couldn't be started"});
	}
	detail::Arrival arrival{path, limit};
	connection.prepare(settings_);
	const detail::WriteFunction write = detail::receive;
	const std::string address{url};
	curl_easy_setopt(connection.handle, CURLOPT_URL, address.c_str());
	curl_easy_setopt(connection.handle, CURLOPT_HTTPGET, 1L);
	curl_easy_setopt(connection.handle, CURLOPT_FOLLOWLOCATION, 1L);
	curl_easy_setopt(connection.handle, CURLOPT_MAXREDIRS, detail::MOST_REDIRECTS);
	curl_easy_setopt(connection.handle, CURLOPT_FAILONERROR, 1L);
	curl_easy_setopt(connection.handle, CURLOPT_WRITEFUNCTION, write);
	curl_easy_setopt(connection.handle, CURLOPT_WRITEDATA, &arrival);
	const auto code = detail::perform_until_answered(connection.handle, [&arrival] { return arrival.size != 0; });
	if (arrival.is_too_big) {
		return fails(Error{ErrorKind::SIZE, "more than the expected " + std::to_string(limit) + " bytes"});
	}
	if (arrival.is_unwritable || (code == CURLE_OK && !arrival.write_pending())) {
		return fails(Error{ErrorKind::FILE, std::string{path} + ": can't be written (no room?)"});
	}
	if (code != CURLE_OK) {
		return fails(detail::network_error(code, connection.error_detail));
	}
	if (expected.size && arrival.size != *expected.size) {
		return fails(Error{ErrorKind::SIZE, std::to_string(arrival.size) + " bytes, not the expected "
			+ std::to_string(*expected.size)});
	}
	Downloaded downloaded{.size = arrival.size, .sha256 = arrival.digest.finish()};
	if (downloaded.sha256.empty()) {
		return fails(Error{ErrorKind::CHECKSUM, "SHA-256 couldn't be computed (libcrypto)"});
	}
	if (!expected.sha256.empty() && downloaded.sha256 != expected.sha256) {
		return fails(Error{ErrorKind::CHECKSUM, "SHA-256 " + downloaded.sha256 + ", not the expected "
			+ expected.sha256});
	}
	return downloaded;
}

Result<Downloaded> Client::download(const DownloadLink &link, const std::string_view path, const Expected &expected)
{
	Expected wanted = expected;
	if (!wanted.size && link.file_size != 0) {
		wanted.size = link.file_size;
	}
	if (wanted.sha256.empty()) {
		wanted.sha256 = link.sha256;
	}
	return download(link.url, path, wanted);
}

Result<std::string> Client::fetch(const DownloadLink &link, const std::uint64_t max_bytes, const Expected &expected)
{
	auto &connection = *connection_;
	if (connection.handle == nullptr) {
		return std::unexpected(Error{ErrorKind::NETWORK, "libcurl couldn't be started"});
	}
	const auto size = expected.size ? expected.size : (link.file_size != 0 ? std::optional{link.file_size} : std::nullopt);
	const auto sha256 = expected.sha256.empty() ? link.sha256 : expected.sha256;
	detail::Arrival arrival{{}, std::min(max_bytes, size.value_or(max_bytes))};
	connection.prepare(settings_);
	const detail::WriteFunction write = detail::receive;
	curl_easy_setopt(connection.handle, CURLOPT_URL, link.url.c_str());
	curl_easy_setopt(connection.handle, CURLOPT_HTTPGET, 1L);
	curl_easy_setopt(connection.handle, CURLOPT_FOLLOWLOCATION, 1L);
	curl_easy_setopt(connection.handle, CURLOPT_MAXREDIRS, detail::MOST_REDIRECTS);
	curl_easy_setopt(connection.handle, CURLOPT_FAILONERROR, 1L);
	curl_easy_setopt(connection.handle, CURLOPT_WRITEFUNCTION, write);
	curl_easy_setopt(connection.handle, CURLOPT_WRITEDATA, &arrival);
	const auto code = detail::perform_until_answered(connection.handle, [&arrival] { return arrival.size != 0; });
	if (arrival.is_too_big) {
		return std::unexpected(Error{ErrorKind::SIZE, "more than " + std::to_string(arrival.limit) + " bytes"});
	}
	if (code != CURLE_OK) {
		return std::unexpected(detail::network_error(code, connection.error_detail));
	}
	if (size && arrival.size != *size) {
		return std::unexpected(Error{ErrorKind::SIZE, std::to_string(arrival.size)
			+ " bytes, not the expected " + std::to_string(*size)});
	}
	if (const auto digest = arrival.digest.finish(); !sha256.empty() && digest != sha256) {
		return std::unexpected(Error{ErrorKind::CHECKSUM, "SHA-256 " + digest + ", not the expected " + sha256});
	}
	return std::move(arrival.bytes);
}

std::string describe(const Error &error)
{
	std::string_view kind;
	switch (error.kind) {
	case ErrorKind::SETTINGS: kind = "settings"; break;
	case ErrorKind::NETWORK: kind = "network"; break;
	case ErrorKind::SERVICE: kind = "service"; break;
	case ErrorKind::RESPONSE: kind = "unexpected answer"; break;
	case ErrorKind::FILE: kind = "file"; break;
	case ErrorKind::SIZE: kind = "size"; break;
	case ErrorKind::CHECKSUM: kind = "checksum"; break;
	}
	std::string text{kind};
	text += ": ";
	if (!error.code.empty()) {
		text += error.code + ": ";
	}
	text += error.message;
	if (error.http_status != 0) {
		text += " (HTTP " + std::to_string(error.http_status) + ")";
	}
	return text;
}

} // namespace bindist
