#include "accounts.h"

#include <algorithm>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace userenv::accounts::detail {

// People's: below are the system's, from LAST_NEW on nobody's (65534)
constexpr std::uint32_t FIRST_NEW = 1000;
constexpr std::uint32_t LAST_NEW = 60000;
constexpr std::uint32_t LOWEST_CLEARANCE = 9;
constexpr std::string_view HOMES = "/data/home/";
constexpr std::string_view SHELL = "/bin/sh";

std::vector<std::string_view> split(std::string_view text, const char separator)
{
	std::vector<std::string_view> parts;
	for (;;) {
		const auto end = text.find(separator);
		parts.push_back(text.substr(0, end));
		if (end == std::string_view::npos) {
			return parts;
		}
		text.remove_prefix(end + 1);
	}
}

std::optional<std::uint32_t> number_in(const std::string_view text)
{
	std::uint32_t value = 0;
	const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
	if (text.empty() || error != std::errc{} || end != text.data() + text.size()) {
		return std::nullopt;
	}
	return value;
}

std::optional<std::uint32_t> id_in(const std::string_view text)
{
	const auto id = number_in(text);
	return id != NO_ID ? id : std::nullopt;
}

void parse(const std::string_view text, std::optional<UserEntry> &entry)
{
	const auto fields = split(text, ':');
	if (fields.size() != 7 || fields[0].empty()) {
		return;
	}
	const auto uid = id_in(fields[2]);
	const auto gid = id_in(fields[3]);
	if (uid && gid) {
		entry = UserEntry{std::string{fields[0]}, std::string{fields[1]}, *uid, *gid, std::string{fields[4]},
			std::string{fields[5]}, std::string{fields[6]}};
	}
}

void parse(const std::string_view text, std::optional<GroupEntry> &entry)
{
	const auto fields = split(text, ':');
	if (fields.size() != 4 || fields[0].empty()) {
		return;
	}
	const auto gid = id_in(fields[2]);
	if (!gid) {
		return;
	}
	GroupEntry group{std::string{fields[0]}, std::string{fields[1]}, *gid, {}};
	for (const auto member : split(fields[3], ',')) {
		if (!member.empty()) {
			group.members.emplace_back(member);
		}
	}
	entry = std::move(group);
}

void parse(const std::string_view text, std::optional<ClearanceEntry> &entry)
{
	constexpr std::string_view BLANKS = " \t";
	const auto comment = std::min(text.find('#'), text.size());
	auto rest = text.substr(0, comment);
	const auto word = [&rest] {
		rest.remove_prefix(std::min(rest.find_first_not_of(BLANKS), rest.size()));
		const auto found = rest.substr(0, rest.find_first_of(BLANKS));
		rest.remove_prefix(found.size());
		return found;
	};
	const auto gid = id_in(word());
	const auto clearance = number_in(word());
	if (gid && clearance && *clearance <= LOWEST_CLEARANCE && word().empty()) {
		entry = ClearanceEntry{*gid, *clearance, std::string{text.substr(comment)}};
	}
}

std::string text_of(const UserEntry &user)
{
	return user.name + ':' + user.password + ':' + std::to_string(user.uid) + ':' + std::to_string(user.gid) + ':'
		+ user.full_name + ':' + user.home + ':' + user.shell;
}

std::string text_of(const GroupEntry &group)
{
	auto text = group.name + ':' + group.password + ':' + std::to_string(group.gid) + ':';
	for (std::size_t i = 0; i < group.members.size(); ++i) {
		text += (i == 0 ? "" : ",") + group.members[i];
	}
	return text;
}

std::string text_of(const ClearanceEntry &entry)
{
	return std::to_string(entry.gid) + ' ' + std::to_string(entry.clearance) + (entry.comment.empty() ? "" : "\t")
		+ entry.comment;
}

template <typename Entry>
std::vector<Line<Entry>> lines_of(std::string_view text)
{
	if (text.ends_with('\n')) {
		text.remove_suffix(1);
	}
	std::vector<Line<Entry>> lines;
	if (text.empty()) {
		return lines;
	}
	for (const auto line : split(text, '\n')) {
		parse(line, lines.emplace_back(Line<Entry>{std::string{line}, std::nullopt}).entry);
	}
	return lines;
}

template <typename Entry>
std::string text_of(const std::vector<Line<Entry>> &lines)
{
	std::string text;
	for (const auto &line : lines) {
		text += line.text;
		text += '\n';
	}
	return text;
}

// The first entry is_it says yes to: of two for one name or number the first counts
template <typename Lines, typename IsIt>
auto find(Lines &lines, const IsIt is_it) -> decltype(&lines.front())
{
	const auto found = std::ranges::find_if(lines, [&](const auto &line) { return line.entry && is_it(*line.entry); });
	return found != lines.end() ? &*found : nullptr;
}

template <typename Entry, typename IsIt>
const Entry *entry_in(const std::vector<Line<Entry>> &lines, const IsIt is_it)
{
	const auto *const line = find(lines, is_it);
	return line != nullptr ? &*line->entry : nullptr;
}

template <typename Entry>
const Entry *entry_at(const std::vector<Line<Entry>> &lines, std::uint32_t index)
{
	return entry_in(lines, [&index](const Entry &) { return index-- == 0; });
}

template <typename Entry>
void add(std::vector<Line<Entry>> &lines, Entry entry)
{
	auto text = text_of(entry);
	lines.push_back({std::move(text), std::move(entry)});
}

template <typename Entry>
void write_out(Line<Entry> &line)
{
	line.text = text_of(*line.entry);
}

auto with_uid(const std::uint32_t uid)
{
	return [uid](const UserEntry &user) { return user.uid == uid; };
}

auto with_gid(const std::uint32_t gid)
{
	return [gid](const auto &entry) { return entry.gid == gid; };
}

// What Linux programs take for a name too
bool is_name(const std::string_view name)
{
	const auto is_letter = [](const char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_'; };
	return !name.empty() && is_letter(name.front()) && std::ranges::all_of(name, [&](const char c) {
		return is_letter(c) || (c >= '0' && c <= '9') || c == '-' || c == '.';
	});
}

bool is_field(const std::string_view text)
{
	return std::ranges::none_of(text, [](const char c) { return c == ':' || static_cast<unsigned char>(c) < ' ' || c == 0x7F; });
}

// One past the highest in use, so that a number whose owner is gone, whose
// files may still be there, comes back as late as possible; NO_ID: none left
template <typename Entry, typename IdOf>
std::uint32_t new_id(const std::vector<Line<Entry>> &lines, const IdOf id_of)
{
	std::uint32_t next = FIRST_NEW;
	for (const auto &line : lines) {
		if (line.entry && id_of(*line.entry) >= next && id_of(*line.entry) < LAST_NEW) {
			next = id_of(*line.entry) + 1;
		}
	}
	const auto is_free = [&](const std::uint32_t id) {
		return entry_in(lines, [&](const Entry &entry) { return id_of(entry) == id; }) == nullptr;
	};
	if (next < LAST_NEW) {
		return next;
	}
	for (next = FIRST_NEW; next < LAST_NEW; ++next) {
		if (is_free(next)) {
			return next;
		}
	}
	return NO_ID;
}

} // namespace userenv::accounts::detail

namespace userenv::accounts {

Accounts::Accounts(const Texts &texts)
	: users_{detail::lines_of<UserEntry>(texts.users)}, groups_{detail::lines_of<GroupEntry>(texts.groups)},
	  clearances_{detail::lines_of<ClearanceEntry>(texts.clearances)}
{
}

Texts Accounts::texts() const
{
	return {detail::text_of(users_), detail::text_of(groups_), detail::text_of(clearances_)};
}

const UserEntry *Accounts::user_at(const std::uint32_t index) const
{
	return detail::entry_at(users_, index);
}

const UserEntry *Accounts::user(const std::uint32_t uid) const
{
	return detail::entry_in(users_, detail::with_uid(uid));
}

const UserEntry *Accounts::user(const std::string_view name) const
{
	return detail::entry_in(users_, [name](const UserEntry &user) { return user.name == name; });
}

const GroupEntry *Accounts::group_at(const std::uint32_t index) const
{
	return detail::entry_at(groups_, index);
}

const GroupEntry *Accounts::group(const std::uint32_t gid) const
{
	return detail::entry_in(groups_, detail::with_gid(gid));
}

const GroupEntry *Accounts::group(const std::string_view name) const
{
	return detail::entry_in(groups_, [name](const GroupEntry &group) { return group.name == name; });
}

std::optional<std::uint32_t> Accounts::clearance(const std::uint32_t gid) const
{
	const auto *const entry = detail::entry_in(clearances_, detail::with_gid(gid));
	return entry != nullptr ? std::optional{entry->clearance} : std::nullopt;
}

namespace detail {

// Nobody but root is in root's group (the user's choice)
bool is_only_roots(const std::uint32_t gid, const std::uint32_t uid)
{
	return gid == 0 && uid != 0;
}

} // namespace detail

std::optional<std::uint32_t> Accounts::clearance_at_login(const UserEntry &user) const
{
	if (user.uid == 0 || user.gid == 0) {
		return std::nullopt;
	}
	return std::max(clearance(user.gid).value_or(UNLINKED_CLEARANCE), LOGIN_LIMIT);
}

std::vector<std::uint32_t> Accounts::groups_of(const UserEntry &user) const
{
	std::vector<std::uint32_t> gids{user.gid};
	for (const auto &line : groups_) {
		if (line.entry && !detail::is_only_roots(line.entry->gid, user.uid)
			&& std::ranges::contains(line.entry->members, user.name) && !std::ranges::contains(gids, line.entry->gid)) {
			gids.push_back(line.entry->gid);
		}
	}
	return gids;
}

AccountChange Accounts::add_user(const std::string_view name, std::uint32_t uid, std::uint32_t gid)
{
	if (!detail::is_name(name)) {
		return AccountChange::INVALID;
	}
	if (user(name) != nullptr || (uid != NO_ID && user(uid) != nullptr)) {
		return AccountChange::EXISTS;
	}
	if (detail::is_only_roots(gid, uid)) {
		return AccountChange::ONLY_ROOT;
	}
	if (uid == NO_ID) {
		uid = detail::new_id(users_, [](const UserEntry &user) { return user.uid; });
	}
	if (uid == NO_ID) {
		return AccountChange::NO_ID_LEFT;
	}
	if (gid == NO_ID) {
		gid = group(uid) == nullptr ? uid : detail::new_id(groups_, [](const GroupEntry &group) { return group.gid; });
		if (gid == NO_ID) {
			return AccountChange::NO_ID_LEFT;
		}
		if (const auto added = add_group(name, gid); added != AccountChange::DONE) {
			return added;
		}
	} else if (group(gid) == nullptr) {
		return AccountChange::NO_SUCH_GROUP;
	}
	detail::add(users_, UserEntry{std::string{name}, "x", uid, gid, {}, std::string{detail::HOMES} + std::string{name},
		std::string{detail::SHELL}});
	return AccountChange::DONE;
}

AccountChange Accounts::remove_user(const std::uint32_t uid)
{
	const auto *const found = user(uid);
	if (found == nullptr) {
		return AccountChange::NO_SUCH_USER;
	}
	if (uid == 0) {
		return AccountChange::IN_USE;
	}
	const auto name = found->name;
	const auto gid = found->gid;
	std::erase_if(users_, [uid](const auto &line) { return line.entry && line.entry->uid == uid; });
	for (auto &line : groups_) {
		if (line.entry && std::erase(line.entry->members, name) != 0) {
			detail::write_out(line);
		}
	}
	if (const auto *const own = group(gid); own != nullptr && own->name == name && own->members.empty()) {
		static_cast<void>(remove_group(gid));	// stays if it is another's default
	}
	return AccountChange::DONE;
}

AccountChange Accounts::set_user_text(const std::uint32_t uid, const UserText which, const std::string_view text)
{
	auto *const line = detail::find(users_, detail::with_uid(uid));
	if (line == nullptr) {
		return AccountChange::NO_SUCH_USER;
	}
	if (!detail::is_field(text)) {
		return AccountChange::INVALID;
	}
	switch (which) {
	case UserText::NAME: {
		if (!detail::is_name(text)) {
			return AccountChange::INVALID;
		}
		if (const auto *const other = user(text)) {
			return other == &*line->entry ? AccountChange::DONE : AccountChange::EXISTS;
		}
		const auto before = std::exchange(line->entry->name, std::string{text});
		for (auto &group : groups_) {
			if (group.entry && std::ranges::contains(group.entry->members, before)) {
				std::ranges::replace(group.entry->members, before, line->entry->name);
				detail::write_out(group);
			}
		}
		break;
	}
	case UserText::FULL_NAME: line->entry->full_name = text; break;
	case UserText::PASSWORD:
		if (text.empty()) {	// no password at all, to other systems
			return AccountChange::INVALID;
		}
		line->entry->password = text;
		break;
	case UserText::HOME:
	case UserText::SHELL:
		if (!text.starts_with('/')) {
			return AccountChange::INVALID;
		}
		(which == UserText::HOME ? line->entry->home : line->entry->shell) = text;
		break;
	default: return AccountChange::INVALID;
	}
	detail::write_out(*line);
	return AccountChange::DONE;
}

AccountChange Accounts::set_user_group(const std::uint32_t uid, const std::uint32_t gid)
{
	auto *const line = detail::find(users_, detail::with_uid(uid));
	if (line == nullptr) {
		return AccountChange::NO_SUCH_USER;
	}
	if (group(gid) == nullptr) {
		return AccountChange::NO_SUCH_GROUP;
	}
	if (detail::is_only_roots(gid, uid)) {
		return AccountChange::ONLY_ROOT;
	}
	line->entry->gid = gid;
	detail::write_out(*line);
	return AccountChange::DONE;
}

AccountChange Accounts::add_group(const std::string_view name, std::uint32_t gid)
{
	if (!detail::is_name(name)) {
		return AccountChange::INVALID;
	}
	if (group(name) != nullptr || (gid != NO_ID && group(gid) != nullptr)) {
		return AccountChange::EXISTS;
	}
	if (gid == NO_ID) {
		gid = detail::new_id(groups_, [](const GroupEntry &group) { return group.gid; });
	}
	if (gid == NO_ID) {
		return AccountChange::NO_ID_LEFT;
	}
	// a line left from an earlier group with this number
	std::erase_if(clearances_, [gid](const auto &line) { return line.entry && line.entry->gid == gid; });
	detail::add(groups_, GroupEntry{std::string{name}, "x", gid, {}});
	return AccountChange::DONE;
}

AccountChange Accounts::remove_group(const std::uint32_t gid)
{
	if (group(gid) == nullptr) {
		return AccountChange::NO_SUCH_GROUP;
	}
	if (detail::entry_in(users_, detail::with_gid(gid)) != nullptr) {
		return AccountChange::IN_USE;
	}
	const auto has_gid = [gid](const auto &line) { return line.entry && line.entry->gid == gid; };
	std::erase_if(groups_, has_gid);
	std::erase_if(clearances_, has_gid);
	return AccountChange::DONE;
}

AccountChange Accounts::rename_group(const std::uint32_t gid, const std::string_view name)
{
	auto *const line = detail::find(groups_, detail::with_gid(gid));
	if (line == nullptr) {
		return AccountChange::NO_SUCH_GROUP;
	}
	if (!detail::is_name(name)) {
		return AccountChange::INVALID;
	}
	if (const auto *const other = group(name)) {
		return other == &*line->entry ? AccountChange::DONE : AccountChange::EXISTS;
	}
	line->entry->name = name;
	detail::write_out(*line);
	return AccountChange::DONE;
}

AccountChange Accounts::add_member(const std::uint32_t gid, const std::uint32_t uid)
{
	auto *const line = detail::find(groups_, detail::with_gid(gid));
	const auto *const member = user(uid);
	if (line == nullptr || member == nullptr) {
		return line == nullptr ? AccountChange::NO_SUCH_GROUP : AccountChange::NO_SUCH_USER;
	}
	if (detail::is_only_roots(gid, uid)) {
		return AccountChange::ONLY_ROOT;
	}
	if (!std::ranges::contains(line->entry->members, member->name)) {
		line->entry->members.push_back(member->name);
		detail::write_out(*line);
	}
	return AccountChange::DONE;
}

AccountChange Accounts::remove_member(const std::uint32_t gid, const std::uint32_t uid)
{
	auto *const line = detail::find(groups_, detail::with_gid(gid));
	const auto *const member = user(uid);
	if (line == nullptr || member == nullptr) {
		return line == nullptr ? AccountChange::NO_SUCH_GROUP : AccountChange::NO_SUCH_USER;
	}
	if (std::erase(line->entry->members, member->name) != 0) {
		detail::write_out(*line);
	}
	return AccountChange::DONE;
}

AccountChange Accounts::set_clearance(const std::uint32_t gid, const std::uint32_t clearance)
{
	const auto *const linked = group(gid);
	if (linked == nullptr) {
		return AccountChange::NO_SUCH_GROUP;
	}
	auto *const line = detail::find(clearances_, detail::with_gid(gid));
	if (clearance == NO_CLEARANCE) {
		std::erase_if(clearances_, [gid](const auto &other) { return other.entry && other.entry->gid == gid; });
	} else if (clearance < LOGIN_LIMIT || clearance > detail::LOWEST_CLEARANCE) {
		return AccountChange::INVALID;
	} else if (line != nullptr) {
		line->entry->clearance = clearance;
		detail::write_out(*line);
	} else {
		detail::add(clearances_, ClearanceEntry{gid, clearance, "# " + linked->name});
	}
	return AccountChange::DONE;
}

} // namespace userenv::accounts
