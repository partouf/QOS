#include "groups.h"
#include "keys.h"

#include "qos/spinlock.h"
#include "qos/modules/userenv.h"
#include "qos/modules/events.h"
#include "qos/modules/programs.h"

#include <algorithm>
#include <new>
#include <string>
#include <map>
#include <vector>

namespace userenv::groups::detail {

struct Group {
	std::uint32_t number;
	std::uint32_t owner;	// the program that made it
	std::string cwd;
	// A tree, not a hash table: std::unordered_map's load factor is a float,
	// and ring 0 has no floating point
	std::map<std::string, std::string, keys::Less> variables;
};

// What a new group starts with
constexpr std::string_view INITIAL_CWD = "/";
// absolute: still right after a cd; the second the daemons and the tools
// that need more privilege (sudo, fdisk), the third on the data partition,
// the fourth the Linux programs installed there (Docs/LinuxPrograms.md),
// last so that QOS's own programs of the same name come first
constexpr std::string_view INITIAL_PATH = "/bin:/sbin:/data/bin:/data/linux/usr/bin";
constexpr std::string_view INITIAL_HOME = "/";
constexpr std::string_view INITIAL_SHELL = "/bin/sh";
// channels' terminals are xterms (Src/modules/channels/grid.h); sshd gives
// its sessions the client's
constexpr std::string_view INITIAL_TERM = "xterm";
// where Wayland clients find the server (sbin/wayland, started at boot:
// $XDG_RUNTIME_DIR/$WAYLAND_DISPLAY, Docs/Wayland.md)
constexpr std::string_view INITIAL_XDG_RUNTIME_DIR = "/run";
constexpr std::string_view INITIAL_WAYLAND_DISPLAY = "wayland-0";
// Node.js only runs here with V8's JIT off (Docs/LinuxPrograms.md): its
// threads would make pages executable while they run, which QKernel refuses
constexpr std::string_view INITIAL_NODE_OPTIONS = "--jitless";

struct Member {
	std::uint32_t program;
	std::uint32_t group;
};

struct State {
	std::vector<Group> groups;
	std::vector<Group> offers;	// without a number yet, each for the next program its owner starts; one per owner
	std::vector<Member> members;
	std::uint32_t last_group = NONE;
	std::map<std::string, std::string, keys::Less> initial;	// what a new group starts with
};

// Made in init()
alignas(State) unsigned char state_space[sizeof(State)];
State *state;
qos::SpinLock lock;	// state
std::uint32_t ended_mailbox;	// programs::TOPIC

// The caller holds lock
Group *find_held(const std::uint32_t number)
{
	const auto found = std::ranges::find(state->groups, number, &Group::number);
	return found == state->groups.end() ? nullptr : &*found;
}

// The caller holds lock
std::uint32_t group_of_held(const std::uint32_t program)
{
	const auto found = std::ranges::find(state->members, program, &Member::program);
	return found == state->members.end() ? NONE : found->group;
}

// program out of its group, and the group away if it was the last one in
// it; the caller holds lock
void leave_held(const std::uint32_t program)
{
	std::erase_if(state->offers, [program](const Group &offer) { return offer.owner == program; });
	const auto group = group_of_held(program);
	if (group == NONE) {
		return;
	}
	std::erase_if(state->members, [program](const Member &member) { return member.program == program; });
	if (std::ranges::find(state->members, group, &Member::group) == state->members.end()) {
		std::erase_if(state->groups, [group](const Group &entry) { return entry.number == group; });
	}
}

bool is_valid_key(const std::string_view key)
{
	return !key.empty() && key.size() <= MAX_KEY && key.find_first_of(std::string_view{"=\0", 2}) == std::string_view::npos;
}

bool has_no_nul(const std::string_view text)
{
	return text.find('\0') == std::string_view::npos;
}

} // namespace userenv::groups::detail

namespace userenv::groups {

bool init()
{
	detail::state = new (detail::state_space) detail::State{};
	detail::state->initial = {{"PATH", std::string{detail::INITIAL_PATH}}, {"HOME", std::string{detail::INITIAL_HOME}},
		{"SHELL", std::string{detail::INITIAL_SHELL}}, {"TERM", std::string{detail::INITIAL_TERM}},
		{"XDG_RUNTIME_DIR", std::string{detail::INITIAL_XDG_RUNTIME_DIR}},
		{"WAYLAND_DISPLAY", std::string{detail::INITIAL_WAYLAND_DISPLAY}},
		{"NODE_OPTIONS", std::string{detail::INITIAL_NODE_OPTIONS}}};
	detail::ended_mailbox = events::new_mailbox();
	return detail::ended_mailbox != events::NONE
		&& events::subscribe(detail::ended_mailbox, events::find_topic(programs::TOPIC), events::ANY) != events::NONE;
}

void forget_ended()
{
	events::Event event{};
	while (events::receive(detail::ended_mailbox, event)) {
		if (event.kind != programs::ENDED) {
			continue;	// LOST: an ended program stays in its group (and keeps it) until it fills up
		}
		const qos::SpinLock::Hold hold{detail::lock};
		detail::leave_held(event.key);
	}
}

std::uint32_t join(const std::uint32_t program, const std::uint32_t parent)
{
	const qos::SpinLock::Hold hold{detail::lock};
	if (const auto group = detail::group_of_held(program); group != NONE) {
		return group;
	}
	const auto offer = std::ranges::find(detail::state->offers, parent, &detail::Group::owner);
	if (parent != programs::NONE && offer != detail::state->offers.end()) {
		offer->number = ++detail::state->last_group;
		offer->owner = program;
		const auto number = offer->number;
		detail::state->groups.push_back(std::move(*offer));
		detail::state->offers.erase(offer);
		detail::state->members.push_back(detail::Member{program, number});
		return number;
	}
	auto group = parent == programs::NONE ? NONE : detail::group_of_held(parent);
	if (group == NONE) {
		group = ++detail::state->last_group;
		auto &made = detail::state->groups.emplace_back(detail::Group{group, program, std::string{detail::INITIAL_CWD}, {}});
		made.variables = detail::state->initial;
	}
	detail::state->members.push_back(detail::Member{program, group});
	return group;
}

bool set_initial_variable(const std::string_view key, const std::string_view value)
{
	if (key.empty() || key.size() > MAX_KEY || value.size() > MAX_VALUE || key.find('=') != std::string_view::npos
		|| !detail::has_no_nul(key) || !detail::has_no_nul(value)) {
		return false;
	}
	const qos::SpinLock::Hold hold{detail::lock};
	auto found = detail::state->initial.find(key);
	if (found != detail::state->initial.end()) {
		found->second = value;
	} else if (detail::state->initial.size() < MAX_VARIABLES) {
		detail::state->initial.emplace(std::string{key}, std::string{value});
	} else {
		return false;
	}
	return true;
}

bool offer(const std::uint32_t parent, const std::span<const char> variables, const std::string_view cwd)
{
	if (cwd.size() > MAX_CWD || !detail::has_no_nul(cwd)) {
		return false;
	}
	detail::Group made{NONE, parent, std::string{cwd.empty() ? detail::INITIAL_CWD : cwd}, {}};
	std::string_view rest{variables.data(), variables.size()};
	while (!rest.empty()) {
		const auto end = rest.find('\0');
		const auto entry = rest.substr(0, end);
		const auto equals = entry.find('=');
		if (end == std::string_view::npos || equals == std::string_view::npos) {
			return false;
		}
		const auto key = entry.substr(0, equals);
		const auto value = entry.substr(equals + 1);
		if (!detail::is_valid_key(key) || value.size() > MAX_VALUE
			|| (made.variables.size() == MAX_VARIABLES && !made.variables.contains(key))) {
			return false;
		}
		made.variables.insert_or_assign(std::string{key}, std::string{value});
		rest.remove_prefix(end + 1);
	}
	withdraw(parent);
	const qos::SpinLock::Hold hold{detail::lock};
	if (const auto *own = detail::find_held(detail::group_of_held(parent)); cwd.empty() && own != nullptr) {
		made.cwd = own->cwd;
	}
	detail::state->offers.push_back(std::move(made));
	return true;
}

bool is_offered(const std::uint32_t parent)
{
	const qos::SpinLock::Hold hold{detail::lock};
	return std::ranges::contains(detail::state->offers, parent, &detail::Group::owner);
}

bool withdraw(const std::uint32_t parent)
{
	const qos::SpinLock::Hold hold{detail::lock};
	return std::erase_if(detail::state->offers, [parent](const detail::Group &offer) { return offer.owner == parent; }) != 0;
}

bool is_member(const std::uint32_t program, const std::uint32_t group)
{
	const qos::SpinLock::Hold hold{detail::lock};
	return group != NONE && detail::group_of_held(program) == group;
}

std::uint32_t copy_cwd(const std::uint32_t group, const std::span<char> buffer)
{
	const qos::SpinLock::Hold hold{detail::lock};
	const auto *entry = detail::find_held(group);
	if (entry == nullptr) {
		return FAILED;
	}
	std::ranges::copy(std::string_view{entry->cwd}.substr(0, buffer.size()), buffer.begin());
	return entry->cwd.size();
}

bool set_cwd(const std::uint32_t group, const std::string_view cwd)
{
	if (cwd.empty() || cwd.size() > MAX_CWD || !detail::has_no_nul(cwd)) {
		return false;
	}
	const qos::SpinLock::Hold hold{detail::lock};
	auto *entry = detail::find_held(group);
	if (entry == nullptr) {
		return false;
	}
	entry->cwd = cwd;
	return true;
}

bool set_variable(const std::uint32_t group, const std::string_view key, const std::string_view value)
{
	if (!detail::is_valid_key(key) || value.size() > MAX_VALUE || !detail::has_no_nul(value)) {
		return false;
	}
	const qos::SpinLock::Hold hold{detail::lock};
	auto *entry = detail::find_held(group);
	if (entry == nullptr) {
		return false;
	}
	const auto found = entry->variables.find(key);
	if (found != entry->variables.end()) {
		found->second = value;
		return true;
	}
	if (entry->variables.size() == MAX_VARIABLES) {
		return false;
	}
	entry->variables.emplace(key, value);
	return true;
}

bool unset_variable(const std::uint32_t group, const std::string_view key)
{
	const qos::SpinLock::Hold hold{detail::lock};
	auto *entry = detail::find_held(group);
	if (entry == nullptr) {
		return false;
	}
	const auto found = entry->variables.find(key);
	if (found != entry->variables.end()) {
		entry->variables.erase(found);
	}
	return true;
}

std::uint32_t copy_variables(const std::uint32_t group, const std::span<char> buffer)
{
	const qos::SpinLock::Hold hold{detail::lock};
	const auto *entry = detail::find_held(group);
	if (entry == nullptr) {
		return FAILED;
	}
	std::uint32_t total = 0;
	for (const auto &[key, value] : entry->variables) {
		const std::uint32_t size = key.size() + 1 + value.size() + 1;
		if (total + size <= buffer.size()) {
			auto *at = buffer.data() + total;
			at = std::ranges::copy(key, at).out;
			*at++ = '=';
			at = std::ranges::copy(value, at).out;
			*at = '\0';
		}
		total += size;
	}
	return total;
}

} // namespace userenv::groups
