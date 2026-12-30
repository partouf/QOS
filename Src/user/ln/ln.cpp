// ln: symbolic links. On a volume that keeps links (ext4, FAT) one is made
// there, by whoever may change its directory (fs::make_link), with the target
// as written: from the root, or from the link's directory. Elsewhere, on the
// QOS volume, it is one of the system's, in fs::LINKS_FILE (etc/links.conf,
// Docs/FsLayers.md, "Links"), which takes clearance 3 or less (sudo): ln changes the file and
// has fs read it again (fs::reload_links).
//
//   ln                      the system's links, "LINK -> TARGET"
//   ln -s [-f] TARGET LINK  LINK a name for TARGET (-f: in place of a link
//                           of that name); for a system's link TARGET is from
//                           the working directory, kept from the root
//   ln -d LINK              the link LINK gone
//
// A link can only be where nothing is, in a directory that is there (also
// under data): what fs refuses, ln puts back as it was. Exits with 0, 1 if nothing was
// changed, 2 for wrong arguments.
#include "links_file.h"

#include "qos/modules/fs.h"
#include "qos/runtime/paths.h"
#include "qos/runtime/print.h"
#include "qos/runtime/program.h"

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace ln::detail {

using namespace std::literals;

constexpr int CHANGED = 0;
constexpr int UNCHANGED = 1;
constexpr int WRONG_ARGUMENTS = 2;

int usage()
{
	qos::runtime::print(qos::runtime::stream::err(),
		"usage: ln                      the system's links (etc/links.conf)\n"
		"       ln -s [-f] TARGET LINK  LINK a name for TARGET (-f: in place of a link there)\n"
		"       ln -d LINK              the link LINK gone\n");
	return WRONG_ARGUMENTS;
}

// The links file's text; empty if there is none, nothing if it can't be read
std::optional<std::string> read_links_file()
{
	const auto size = fs::size(fs::LINKS_FILE);
	if (size == fs::NO_SIZE) {
		return fs::exists(fs::LINKS_FILE) ? std::nullopt : std::optional<std::string>{std::string{}};
	}
	std::string text(size, '\0');
	if (fs::read(fs::LINKS_FILE, 0, std::span<char>{text.data(), text.size()}) != size) {
		return std::nullopt;
	}
	return text;
}

// text as the whole links file (made if there is none); false if it can't be
bool write_links_file(const std::string_view text)
{
	if (!fs::exists(fs::LINKS_FILE) && !fs::create(fs::LINKS_FILE)) {
		return false;
	}
	std::uint64_t written = 0;
	while (written < text.size()) {
		const auto count = fs::write(fs::LINKS_FILE, written, std::span<const char>{text.substr(written)});
		if (count == fs::FAILED || count == 0) {
			return false;
		}
		written += count;
	}
	return fs::truncate(fs::LINKS_FILE, static_cast<std::uint32_t>(text.size()));
}

// Whether a link is at path now (fs has it)
bool is_link(const std::string_view path)
{
	fs::Entry entry;
	return fs::status(path, entry) && entry.type == fs::Type::LINK;
}

int list(const std::string_view text)
{
	for (const auto &link : links_file::links_in(text)) {
		qos::runtime::println("/{} -> /{}{}", link.path, link.target, is_link(link.path) ? ""sv : "  (refused by fs)"sv);
	}
	return CHANGED;
}

// The links file as changed, fs reading it again; false (and the file as it
// was) if it can't be written
bool change(const std::string_view before, const std::string_view after)
{
	if (!write_links_file(after)) {
		qos::runtime::println(qos::runtime::stream::err(), "ln: {} can't be written", fs::LINKS_FILE);
		static_cast<void>(write_links_file(before));
		return false;
	}
	static_cast<void>(fs::reload_links());
	return true;
}

// LINK made on its volume; NOT_ON_VOLUME if it is for LINKS_FILE
fs::LinkResult make_on_volume(const std::string_view link, const std::string_view target, const bool is_forced)
{
	const auto result = fs::make_link(link, target);
	if (result == fs::LinkResult::EXISTS && is_forced && is_link(link) && fs::remove(link)) {
		return fs::make_link(link, target);
	}
	return result;
}

int report(const fs::LinkResult result, const std::string_view link)
{
	auto why = ""sv;
	switch (result) {
	case fs::LinkResult::MADE: return CHANGED;
	case fs::LinkResult::EXISTS: why = is_link(link) ? "is a link already (-f replaces it)"sv : "is there already"sv; break;
	case fs::LinkResult::NO_DIRECTORY: why = "can't be made: its directory isn't there"sv; break;
	case fs::LinkResult::BAD_TARGET: why = "can't be made: not a target for a link"sv; break;
	case fs::LinkResult::NOT_ON_VOLUME:
	case fs::LinkResult::REFUSED: why = "can't be made: its directory isn't yours to change, or the volume can't be written"sv; break;
	}
	qos::runtime::println(qos::runtime::stream::err(), "ln: /{} {}", link, why);
	return UNCHANGED;
}

int add(const std::string_view text, const std::string_view target_given, const std::string_view link_given,
	const bool is_forced)
{
	const auto link = qos::runtime::paths::fs_path(link_given);
	const auto target = qos::runtime::paths::fs_path(target_given);
	if (link.empty() || target.empty()) {
		return usage();
	}
	const bool was_link = links_file::has_link(text, link);
	if (!was_link) {
		if (const auto result = make_on_volume(link, target_given, is_forced); result != fs::LinkResult::NOT_ON_VOLUME) {
			return report(result, link);
		}
	}
	if (was_link && !is_forced) {
		qos::runtime::println(qos::runtime::stream::err(), "ln: /{} is a link already (-f replaces it)", link);
		return UNCHANGED;
	}
	if (!was_link && fs::exists(link)) {
		qos::runtime::println(qos::runtime::stream::err(), "ln: /{} is there already", link);
		return UNCHANGED;
	}
	if (!change(text, links_file::with_link(links_file::without_link(text, link), link, target))) {
		return UNCHANGED;
	}
	if (!is_link(link)) {
		qos::runtime::println(qos::runtime::stream::err(),
			"ln: fs refused /{} (something is there, or its directory isn't): left as it was", link);
		static_cast<void>(change(text, text));
		return UNCHANGED;
	}
	return CHANGED;
}

int remove(const std::string_view text, const std::string_view link_given)
{
	const auto link = qos::runtime::paths::fs_path(link_given);
	if (!links_file::has_link(text, link)) {
		if (is_link(link)) {
			if (fs::remove(link)) {
				return CHANGED;
			}
			qos::runtime::println(qos::runtime::stream::err(), "ln: /{} isn't yours to remove", link);
			return UNCHANGED;
		}
		qos::runtime::println(qos::runtime::stream::err(), "ln: /{} is no link", link);
		return UNCHANGED;
	}
	return change(text, links_file::without_link(text, link)) ? CHANGED : UNCHANGED;
}

} // namespace ln::detail

int main()
{
	namespace detail = ln::detail;
	const auto arguments = qos::runtime::arguments();
	const auto text = detail::read_links_file();
	if (!text) {
		qos::runtime::println(qos::runtime::stream::err(), "ln: {} can't be read", fs::LINKS_FILE);
		return detail::UNCHANGED;
	}
	if (arguments.empty()) {
		return detail::list(*text);
	}
	const std::string_view option = arguments[0];
	if (option == "-d" && arguments.size() == 2) {
		return detail::remove(*text, arguments[1]);
	}
	if (option == "-s" && arguments.size() == 3) {
		return detail::add(*text, arguments[1], arguments[2], false);
	}
	if (option == "-s" && arguments.size() == 4 && std::string_view{arguments[1]} == "-f") {
		return detail::add(*text, arguments[2], arguments[3], true);
	}
	return detail::usage();
}
