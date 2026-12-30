// Ubuntu's package lists on this machine (see list_store.h)
#include "list_store.h"
#include "../files.h"
#include "../layout.h"
#include "decompressor.h"
#include "release_file.h"

#include "qos/modules/fs.h"
#include "qos/runtime/format.h"
#include "qos/runtime/print.h"
#include "qos/runtime/stream.h"

#include <algorithm>
#include <charconv>
#include <expected>
#include <map>
#include <vector>

namespace pkg::ubuntu::detail {

constexpr std::string_view UBUNTUS_MIRROR = "http://archive.ubuntu.com/ubuntu";
constexpr std::string_view SUITES[] = {"noble", "noble-updates"};	// 24.04, whose C library linux-runtime has
constexpr std::string_view COMPONENTS[] = {"main", "universe"};
constexpr std::uint64_t MOST_RELEASE = 16 * 1024 * 1024;
constexpr std::size_t PIECE = 256 * 1024;

std::string list_file(const std::string_view suite, const std::string_view component)
{
	return std::string{layout::UBUNTU_LISTS} + "/" + std::string{suite} + "-" + std::string{component};
}

// What was fetched last: "date SUITE" -> seconds, "list SUITE-COMPONENT" ->
// the SHA-256 of the list it was made from; a line each
class State {
public:
	State()
	{
		const auto text = files::read_whole(PATH).value_or(std::string{});
		for (std::size_t at = 0; at < text.size();) {
			const auto end = std::min(text.find('\n', at), text.size());
			const auto line = std::string_view{text}.substr(at, end - at);
			if (const auto space = line.rfind(' '); space != std::string_view::npos) {
				values_.emplace(line.substr(0, space), line.substr(space + 1));
			}
			at = end + 1;
		}
	}

	std::string value(const std::string &key) const
	{
		const auto found = values_.find(key);
		return found == values_.end() ? std::string{} : found->second;
	}

	bool set(const std::string &key, std::string value)
	{
		values_[key] = std::move(value);
		std::string text;
		for (const auto &[name, kept] : values_) {
			text += name + " " + kept + "\n";
		}
		return files::write_whole(PATH, text);
	}

private:
	static constexpr std::string_view PATH = "data/var/pkg/ubuntu/state";
	std::map<std::string, std::string> values_;
};

class FileWriter {
public:
	explicit FileWriter(std::string path)
		: path_{std::move(path)}
	{
		is_good_ = (!fs::exists(path_) || fs::remove(path_)) && fs::create(path_);
	}

	bool add(const std::string_view text)
	{
		pending_ += text;
		return pending_.size() < PIECE || flush();
	}

	bool flush()
	{
		for (std::size_t done = 0; is_good_ && done < pending_.size();) {
			const auto written = fs::write(path_, offset_, std::span<const char>{pending_}.subspan(done));
			is_good_ = written != 0 && written != fs::FAILED;
			offset_ += written;
			done += written;
		}
		pending_.clear();
		return is_good_;
	}

private:
	std::string path_;
	std::string pending_;
	std::uint64_t offset_ = 0;
	bool is_good_ = false;
};

// The packed list at from, unpacked and cut down, as the file to
std::expected<void, std::string> keep_list(const std::string &from, const std::string &to)
{
	const auto new_file = to + ".new";
	ListFilter filter;
	FileWriter writer{new_file};
	Decompressor unpack{[&](const std::span<const std::byte> bytes) {
		filter.add({reinterpret_cast<const char *>(bytes.data()), bytes.size()});
		return writer.add(filter.take());
	}};
	const auto size = fs::size(from);
	std::vector<char> piece(PIECE);
	for (std::uint64_t offset = 0; offset < size;) {
		const auto got = fs::read(from, offset, piece);
		if (got == 0 || got == fs::FAILED || !unpack.add(std::as_bytes(std::span{piece}.first(got)))) {
			static_cast<void>(fs::remove(new_file));
			return std::unexpected(unpack.error().empty() ? new_file + ": can't be written" : unpack.error());
		}
		offset += got;
	}
	filter.finish();
	if (!unpack.is_complete() || !writer.add(filter.take()) || !writer.flush() || !fs::rename(new_file, to)) {
		static_cast<void>(fs::remove(new_file));
		return std::unexpected(unpack.is_complete() ? to + ": can't be written" : "cut short");
	}
	return {};
}

std::expected<ReleaseFile, std::string> fetch_release(bindist::Client &client, const std::string &suite_url,
	const std::string_view suite, State &state)
{
	const std::string path = std::string{layout::DOWNLOADS} + "/InRelease";
	const auto got = client.download(suite_url + "/InRelease", path, {.size = {}, .sha256 = {}});
	if (!got) {
		return std::unexpected(bindist::describe(got.error()));
	}
	const auto text = got->size <= MOST_RELEASE ? files::read_whole(path) : std::nullopt;
	static_cast<void>(fs::remove(path));
	auto release = text ? ReleaseFile::verified(*text) : std::unexpected(std::string{"its release file can't be read"});
	if (!release) {
		return release;
	}
	const auto made_at = release->made_at();
	if (release->suite() != suite || !made_at) {
		return std::unexpected("its release file is for " + std::string{release->suite()});
	}
	const auto key = "date " + std::string{suite};
	const auto before = state.value(key);
	std::int64_t seen = 0;
	std::from_chars(before.data(), before.data() + before.size(), seen);
	if (*made_at < seen) {
		return std::unexpected("its release file is older than the last one (an old mirror?)");
	}
	if (!state.set(key, std::to_string(*made_at))) {
		return std::unexpected(std::string{layout::UBUNTU_LISTS} + " can't be written (needs sudo?)");
	}
	return release;
}

// Whether a new list was put in place; false if it was up to date
std::expected<bool, std::string> update_list(bindist::Client &client, const std::string &suite_url, const std::string_view suite,
	const std::string_view component, const ReleaseFile &release, State &state)
{
	const auto directory = std::string{component} + "/binary-amd64";
	const auto listed = release.file(directory + "/Packages.xz");
	if (!listed) {
		return std::unexpected("not in the release file");
	}
	const auto kept = list_file(suite, component);
	const auto key = "list " + std::string{suite} + "-" + std::string{component};
	if (state.value(key) == listed->sha256 && fs::exists(kept)) {
		return false;
	}
	const auto packed = std::string{layout::DOWNLOADS} + "/Packages.xz";
	// by its hash: the one this release file means, also while the mirror changes
	const auto got = client.download(suite_url + "/" + directory + "/by-hash/SHA256/" + listed->sha256, packed,
		{.size = listed->size, .sha256 = listed->sha256});
	if (!got) {
		return std::unexpected(bindist::describe(got.error()));
	}
	const auto done = keep_list(packed, kept);
	static_cast<void>(fs::remove(packed));
	if (!done) {
		return std::unexpected(done.error());
	}
	if (!state.set(key, listed->sha256)) {
		return std::unexpected(std::string{layout::UBUNTU_LISTS} + " can't be written");
	}
	return true;
}

void say_problem(const std::string_view suite, const std::string_view what, const std::string_view why)
{
	qos::runtime::println(qos::runtime::stream::err(), "pkg: ubuntu {}{}: {}", suite, what, why);
}

} // namespace pkg::ubuntu::detail

namespace pkg::ubuntu {

std::string mirror_of(const bindist::Settings &settings)
{
	auto mirror = std::string{settings.value_of("ubuntu-mirror")};
	if (mirror.empty()) {
		mirror = detail::UBUNTUS_MIRROR;
	}
	while (mirror.ends_with('/')) {
		mirror.pop_back();
	}
	return mirror == "off" ? std::string{} : mirror;
}

bool update_lists(bindist::Client &client, const std::string_view mirror)
{
	if (!files::make_directories(layout::UBUNTU_LISTS)) {
		detail::say_problem("lists", "", std::string{layout::UBUNTU_LISTS} + " can't be made (needs sudo?)");
		return false;
	}
	detail::State state;
	bool is_complete = true;
	for (const auto suite : detail::SUITES) {
		const auto suite_url = std::string{mirror} + "/dists/" + std::string{suite};
		const auto release = detail::fetch_release(client, suite_url, suite, state);
		if (!release) {
			detail::say_problem(suite, "", release.error());
			is_complete = false;
			continue;
		}
		for (const auto component : detail::COMPONENTS) {
			const auto updated = detail::update_list(client, suite_url, suite, component, *release, state);
			if (!updated) {
				detail::say_problem(suite, " " + std::string{component}, updated.error());
				is_complete = false;
			} else if (*updated) {
				qos::runtime::println("ubuntu {} {}: new list", suite, component);
			}
		}
	}
	return is_complete;
}

PackageList read_lists()
{
	std::vector<std::string> lists;
	for (const auto suite : detail::SUITES) {
		for (const auto component : detail::COMPONENTS) {
			if (auto text = files::read_whole(detail::list_file(suite, component))) {
				lists.push_back(std::move(*text));
			}
		}
	}
	return PackageList{std::move(lists)};
}

} // namespace pkg::ubuntu
