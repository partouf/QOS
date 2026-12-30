#include "account_files.h"
#include "homes.h"

#include "qos/modules/fs.h"
#include "qos/modules/programs.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace userenv::account_files::detail {

constexpr std::string_view USERS = "etc/passwd";
constexpr std::string_view GROUPS = "etc/group";
constexpr std::string_view CLEARANCES = "etc/clearances";
constexpr std::string_view HOMES = "etc/homes.conf";
constexpr std::string_view NEW = "etc/accounts.new";

// Whether a change is being made. Not a lock to wait on: writing waits for
// the disk, and on a shared core the waiting program would keep the other out
constinit std::atomic<bool> is_changing{false};

class Changing {
public:
	Changing() : is_ours_{!is_changing.exchange(true, std::memory_order_acquire)} {}
	~Changing()
	{
		if (is_ours_) {
			is_changing.store(false, std::memory_order_release);
		}
	}
	Changing(const Changing &) = delete;
	Changing &operator=(const Changing &) = delete;

	bool is_ours() const { return is_ours_; }

private:
	bool is_ours_;
};

bool read(const std::string_view path, std::string &text, std::uint32_t &required)
{
	fs::Entry entry;
	if (!fs::status(path, entry)) {
		text.clear();
		required = programs::CLEARANCE_PRIVILEGED_USERS;	// as it will be made
		return true;
	}
	required = entry.clearance;
	text.resize(entry.size);
	fs::Entry after;	// the same file still: not one put in its place meanwhile
	return fs::read(path, 0, std::span<char>{text.data(), text.size()}) == text.size() && fs::status(path, after)
		&& after.size == entry.size && after.clearance == entry.clearance;
}

std::uint32_t required_after(const std::uint32_t required)
{
	return std::min(required, programs::CLEARANCE_PRIVILEGED_USERS);
}

// A new file put in its place: cut short, the old one holds
bool replace(const std::string_view path, const std::string_view text, const std::uint32_t required)
{
	if (fs::exists(NEW) && !fs::remove(NEW)) {
		return false;
	}
	if (!fs::create_for(NEW, required_after(required))) {
		return false;
	}
	if ((!text.empty() && fs::write(NEW, 0, std::span<const char>{text.data(), text.size()}) != text.size())
		|| !fs::rename(NEW, path)) {
		fs::remove(NEW);
		return false;
	}
	return true;
}

struct File {
	std::string_view path;
	std::string accounts::Texts::*text;
	std::uint32_t Required::*required;
};
constexpr File USER_FILE{USERS, &accounts::Texts::users, &Required::users};
constexpr File GROUP_FILE{GROUPS, &accounts::Texts::groups, &Required::groups};
constexpr File CLEARANCE_FILE{CLEARANCES, &accounts::Texts::clearances, &Required::clearances};

// make_it(accounts, stored)
template <typename MakeIt>
AccountChange change(const Order order, const MakeIt make_it)
{
	const auto caller = programs::clearance(programs::current());
	if (caller > programs::CLEARANCE_PRIVILEGED_USERS) {
		return AccountChange::NOT_ALLOWED;
	}
	const Changing changing;
	if (!changing.is_ours()) {
		return AccountChange::BUSY;
	}
	const auto stored = load();
	if (!stored) {
		return AccountChange::NOT_WRITTEN;
	}
	accounts::Accounts accounts{stored->texts};
	const auto before = accounts.texts();	// the same but for a missing last newline
	if (const auto made = make_it(accounts, *stored); made != AccountChange::DONE) {
		return made;
	}
	const auto after = accounts.texts();
	auto files = std::array{GROUP_FILE, CLEARANCE_FILE, USER_FILE};
	if (order == Order::REMOVING) {
		std::ranges::reverse(files);
	}
	const auto differs = [&](const File &file) { return before.*file.text != after.*file.text; };
	for (const auto &file : files) {
		if (differs(file) && stored->required.*file.required < caller) {
			return AccountChange::NOT_ALLOWED;
		}
	}
	for (const auto &file : files) {
		if (differs(file) && !replace(file.path, after.*file.text, stored->required.*file.required)) {
			return AccountChange::NOT_WRITTEN;
		}
	}
	return AccountChange::DONE;
}

} // namespace userenv::account_files::detail

namespace userenv::account_files {

std::optional<Stored> load()
{
	// A file may be replaced while it is read: then once more
	for (int attempt = 0; attempt < 3; ++attempt) {
		Stored stored;
		if (detail::read(detail::USERS, stored.texts.users, stored.required.users)
			&& detail::read(detail::GROUPS, stored.texts.groups, stored.required.groups)
			&& detail::read(detail::CLEARANCES, stored.texts.clearances, stored.required.clearances)) {
			return stored;
		}
	}
	return std::nullopt;
}

AccountChange change(const Order order, const std::function<AccountChange(accounts::Accounts &)> &make_it)
{
	return detail::change(order, [&make_it](accounts::Accounts &accounts, const Stored &) { return make_it(accounts); });
}

AccountChange set_clearance(const std::uint32_t gid, const std::uint32_t clearance)
{
	return detail::change(Order::ADDING, [=](accounts::Accounts &accounts, const Stored &stored) {
		// a lower one than the file will require wouldn't count
		return clearance < detail::required_after(stored.required.clearances) ? AccountChange::NOT_ALLOWED
			: accounts.set_clearance(gid, clearance);
	});
}

std::string homes()
{
	std::string text;
	std::uint32_t required = 0;
	return userenv::home_places::place_in(detail::read(detail::HOMES, text, required) ? text : std::string{});
}

AccountChange set_homes(const std::string_view place)
{
	const auto caller = programs::clearance(programs::current());
	if (caller > programs::CLEARANCE_PRIVILEGED_USERS) {
		return AccountChange::NOT_ALLOWED;
	}
	if (!userenv::home_places::is_place(place)) {
		return AccountChange::INVALID;
	}
	const detail::Changing changing;
	if (!changing.is_ours()) {
		return AccountChange::BUSY;
	}
	std::string text;
	std::uint32_t required = 0;
	if (!detail::read(detail::HOMES, text, required)) {
		return AccountChange::NOT_WRITTEN;
	}
	if (required < caller) {
		return AccountChange::NOT_ALLOWED;
	}
	return detail::replace(detail::HOMES, userenv::home_places::text_for(place), required) ? AccountChange::DONE : AccountChange::NOT_WRITTEN;
}

} // namespace userenv::account_files
