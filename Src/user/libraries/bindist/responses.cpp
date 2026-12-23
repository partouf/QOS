// The API's answers read from JSON (see responses.h)
#include "bindist/responses.h"

#include <sajson.h>

#include <algorithm>
#include <cmath>
#include <optional>
#include <utility>

namespace bindist::responses::detail {

Error malformed(std::string message)
{
	return Error{ErrorKind::RESPONSE, std::move(message)};
}

std::optional<sajson::value> member(const sajson::value &object, const std::string_view name)
{
	if (object.get_type() != sajson::TYPE_OBJECT) {
		return std::nullopt;
	}
	const sajson::string key(name.data(), name.size());
	if (object.find_object_key(key) == object.get_length()) {
		return std::nullopt;
	}
	return object.get_value_of_key(key);
}

// A string member; empty when missing, null or not a string
std::string text_of(const sajson::value &object, const std::string_view name)
{
	const auto value = member(object, name);
	if (!value || value->get_type() != sajson::TYPE_STRING) {
		return {};
	}
	return {value->as_cstring(), value->get_string_length()};
}

// A member that must be a string; nullopt if it isn't
std::optional<std::string> required_text(const sajson::value &object, const std::string_view name)
{
	const auto value = member(object, name);
	if (!value || value->get_type() != sajson::TYPE_STRING) {
		return std::nullopt;
	}
	return std::string{value->as_cstring(), value->get_string_length()};
}

bool flag_of(const sajson::value &object, const std::string_view name, const bool missing)
{
	const auto value = member(object, name);
	if (!value) {
		return missing;
	}
	if (value->get_type() == sajson::TYPE_TRUE) {
		return true;
	}
	return value->get_type() == sajson::TYPE_FALSE ? false : missing;
}

// A count or a size: a whole number of 0 or more (sajson gives a double
// above 2^31; exact up to 2^53); 0 when missing or not one
std::uint64_t count_of(const sajson::value &object, const std::string_view name)
{
	const auto value = member(object, name);
	if (!value || (value->get_type() != sajson::TYPE_INTEGER && value->get_type() != sajson::TYPE_DOUBLE)) {
		return 0;
	}
	const double number = value->get_number_value();
	if (!(number >= 0) || number > 9007199254740992.0 || std::floor(number) != number) {
		return 0;
	}
	return static_cast<std::uint64_t>(number);
}

std::vector<std::string> texts_of(const sajson::value &object, const std::string_view name)
{
	std::vector<std::string> texts;
	const auto value = member(object, name);
	if (!value || value->get_type() != sajson::TYPE_ARRAY) {
		return texts;
	}
	for (std::size_t i = 0; i < value->get_length(); ++i) {
		const auto element = value->get_array_element(i);
		if (element.get_type() == sajson::TYPE_STRING) {
			texts.emplace_back(element.as_cstring(), element.get_string_length());
		}
	}
	return texts;
}

// The document's "data", after checking the envelope; parsed holds the
// document (sajson's values point into it)
Result<sajson::value> data_of(const sajson::document &parsed)
{
	if (!parsed.is_valid()) {
		return std::unexpected(malformed("not JSON (line " + std::to_string(parsed.get_error_line()) + ", column "
			+ std::to_string(parsed.get_error_column()) + ": " + parsed.get_error_message_as_string() + ")"));
	}
	const auto root = parsed.get_root();
	if (root.get_type() != sajson::TYPE_OBJECT) {
		return std::unexpected(malformed("the answer isn't a JSON object"));
	}
	if (!flag_of(root, "success", false)) {
		const auto error = member(root, "error");
		Error failure{ErrorKind::SERVICE, "the service reported a failure"};
		if (error) {
			failure.code = text_of(*error, "code");
			if (const auto message = text_of(*error, "message"); !message.empty()) {
				failure.message = message;
			}
		}
		return std::unexpected(failure);
	}
	const auto data = member(root, "data");
	if (!data) {
		return std::unexpected(malformed("the answer has no data"));
	}
	return *data;
}

sajson::document parse(std::string &text)
{
	return sajson::parse(sajson::dynamic_allocation(), sajson::mutable_string_view(text.size(), text.data()));
}

Result<Application> application_of(const sajson::value &object)
{
	const auto id = required_text(object, "applicationId");
	if (!id || id->empty()) {
		return std::unexpected(malformed("an application without an applicationId"));
	}
	return Application{
		.id = *id,
		.name = text_of(object, "name"),
		.description = text_of(object, "description"),
		.is_active = flag_of(object, "isActive", true),
		.tags = texts_of(object, "tags"),
		.latest_version = text_of(object, "latestVersion"),
		.created_at = text_of(object, "createdAt"),
		.updated_at = text_of(object, "updatedAt"),
	};
}

Result<Version> version_of(const sajson::value &object)
{
	const auto version = required_text(object, "version");
	if (!version || version->empty()) {
		return std::unexpected(malformed("a version without its version string"));
	}
	return Version{
		.id = text_of(object, "versionId"),
		.application_id = text_of(object, "applicationId"),
		.version = *version,
		.release_notes = text_of(object, "releaseNotes"),
		.is_active = flag_of(object, "isActive", true),
		.is_enabled = flag_of(object, "isEnabled", true),	// missing: enabled, as the server defaults
		.file_size = count_of(object, "fileSize"),
		.download_count = count_of(object, "downloadCount"),
		.sha256 = sha256_of(text_of(object, "checksum")),
		.created_at = text_of(object, "createdAt"),
		.updated_at = text_of(object, "updatedAt"),
	};
}

Result<VersionFile> file_of(const sajson::value &object)
{
	const auto id = required_text(object, "fileId");
	const auto name = required_text(object, "fileName");
	if (!id || id->empty() || !name || name->empty()) {
		return std::unexpected(malformed("a file without its fileId or fileName"));
	}
	return VersionFile{
		.id = *id,
		.name = *name,
		.type = file_type_of(text_of(object, "fileType")),
		.size = count_of(object, "fileSize"),
		.sha256 = sha256_of(text_of(object, "checksum")),
		.order = static_cast<std::uint32_t>(std::min<std::uint64_t>(count_of(object, "order"), UINT32_MAX)),
		.description = text_of(object, "description"),
	};
}

// The list under name in data, each element read by read_one
template <typename T, typename Read>
Result<std::vector<T>> list_of(const sajson::value &data, const std::string_view name, Read read_one)
{
	const auto list = member(data, name);
	if (!list || list->get_type() != sajson::TYPE_ARRAY) {
		return std::unexpected(malformed("the answer has no list \"" + std::string{name} + "\""));
	}
	std::vector<T> items;
	items.reserve(list->get_length());
	for (std::size_t i = 0; i < list->get_length(); ++i) {
		auto item = read_one(list->get_array_element(i));
		if (!item) {
			return std::unexpected(item.error());
		}
		items.push_back(std::move(*item));
	}
	return items;
}

} // namespace bindist::responses::detail

namespace bindist::responses {

std::string sha256_of(std::string_view checksum)
{
	constexpr std::string_view PREFIX = "sha256:";
	constexpr std::size_t HEX_DIGITS = 64;
	if (checksum.size() == PREFIX.size() + HEX_DIGITS && checksum.starts_with(PREFIX)) {
		checksum.remove_prefix(PREFIX.size());
	}
	if (checksum.size() != HEX_DIGITS) {
		return {};
	}
	std::string hex;
	hex.reserve(HEX_DIGITS);
	for (const char c : checksum) {
		if (c >= '0' && c <= '9') {
			hex += c;
		} else if (c >= 'a' && c <= 'f') {
			hex += c;
		} else if (c >= 'A' && c <= 'F') {
			hex += static_cast<char>(c - 'A' + 'a');
		} else {
			return {};
		}
	}
	return hex;
}

FileType file_type_of(const std::string_view name)
{
	if (name == "MAIN") {
		return FileType::MAIN;
	}
	if (name == "DEPENDENCY") {
		return FileType::DEPENDENCY;
	}
	if (name == "CONFIGURATION") {
		return FileType::CONFIGURATION;
	}
	if (name == "DOCUMENTATION") {
		return FileType::DOCUMENTATION;
	}
	return FileType::OTHER;
}

Result<ApplicationPage> applications(std::string text, const std::uint32_t page)
{
	const auto parsed = detail::parse(text);
	const auto data = detail::data_of(parsed);
	if (!data) {
		return std::unexpected(data.error());
	}
	auto list = detail::list_of<Application>(*data, "applications", detail::application_of);
	if (!list) {
		return std::unexpected(list.error());
	}
	ApplicationPage result{.applications = std::move(*list), .next_cursor = std::nullopt, .next_page = std::nullopt};
	if (const auto pagination = detail::member(*data, "pagination")) {
		if (const auto cursor = detail::text_of(*pagination, "nextCursor");
			detail::flag_of(*pagination, "hasMore", false) && !cursor.empty()) {
			result.next_cursor = cursor;
		}
	} else if (const auto meta = detail::member(parsed.get_root(), "meta")) {
		if (const auto counted = detail::member(*meta, "pagination"); counted && detail::flag_of(*counted, "hasNext", false)) {
			const auto current = detail::count_of(*counted, "page");
			result.next_page = static_cast<std::uint32_t>((current != 0 ? current : page) + 1);
		}
	}
	return result;
}

Result<Application> application(std::string text)
{
	const auto parsed = detail::parse(text);
	const auto data = detail::data_of(parsed);
	if (!data) {
		return std::unexpected(data.error());
	}
	return detail::application_of(*data);
}

Result<std::vector<Version>> versions(std::string text)
{
	const auto parsed = detail::parse(text);
	const auto data = detail::data_of(parsed);
	if (!data) {
		return std::unexpected(data.error());
	}
	return detail::list_of<Version>(*data, "versions", detail::version_of);
}

Result<std::vector<VersionFile>> files(std::string text)
{
	const auto parsed = detail::parse(text);
	const auto data = detail::data_of(parsed);
	if (!data) {
		return std::unexpected(data.error());
	}
	auto list = detail::list_of<VersionFile>(*data, "files", detail::file_of);
	if (list) {
		std::ranges::stable_sort(*list, {}, &VersionFile::order);
	}
	return list;
}

Result<DownloadLink> download_link(std::string text)
{
	const auto parsed = detail::parse(text);
	const auto data = detail::data_of(parsed);
	if (!data) {
		return std::unexpected(data.error());
	}
	auto url = detail::text_of(*data, "downloadUrl");
	if (url.empty()) {
		url = detail::text_of(*data, "url");
	}
	if (url.empty()) {
		return std::unexpected(detail::malformed("a download link without its URL"));
	}
	return DownloadLink{
		.download_id = detail::text_of(*data, "downloadId"),
		.url = std::move(url),
		.expires_at = detail::text_of(*data, "expiresAt"),
		.file_name = detail::text_of(*data, "fileName"),
		.file_size = detail::count_of(*data, "fileSize"),
		.sha256 = sha256_of(detail::text_of(*data, "checksum")),
	};
}

Result<ShareLink> share_link(std::string text)
{
	const auto parsed = detail::parse(text);
	const auto data = detail::data_of(parsed);
	if (!data) {
		return std::unexpected(data.error());
	}
	auto url = detail::text_of(*data, "shareUrl");
	if (url.empty()) {
		return std::unexpected(detail::malformed("a share link without its shareUrl"));
	}
	return ShareLink{.url = std::move(url), .token = detail::text_of(*data, "token"),
		.expires_at = detail::text_of(*data, "expiresAt")};
}

Error service_error(std::string text, const long http_status)
{
	const auto parsed = detail::parse(text);
	auto error = Error{ErrorKind::SERVICE, "HTTP status " + std::to_string(http_status), http_status};
	if (!parsed.is_valid()) {
		return error;
	}
	if (const auto inner = detail::member(parsed.get_root(), "error")) {
		error.code = detail::text_of(*inner, "code");
		if (auto message = detail::text_of(*inner, "message"); !message.empty()) {
			error.message = std::move(message);
		}
	}
	return error;
}

} // namespace bindist::responses
