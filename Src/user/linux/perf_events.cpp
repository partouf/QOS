// perf_event_open (perf_events.h)
#include <cstdint>
#include <span>

namespace perf {	// weak: a machine without the device may lack the module
[[gnu::weak]] bool info(std::span<char> out);
[[gnu::weak]] std::uint32_t claim(std::uint64_t selection);
[[gnu::weak]] bool release(std::uint32_t cpu, std::uint32_t counter);
}

#include "perf_events.h"
#include "files.h"
#include "translation.h"

#include "descriptors.h"	// libposix's: a kind of descriptor of its own

#include "qos/modules/cpus.h"
#include "qos/modules/perf.h"
#include "qos/runtime/records.h"

#include <algorithm>
#include <cerrno>
#include <cstdint>
#include <cstring>
#include <ctime>
#include <fcntl.h>
#include <span>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>
#include <x86intrin.h>

namespace linux_layer::perf_events::detail {

namespace descriptors = qos::posix::descriptors;

// struct perf_event_attr (<linux/perf_event.h>) as far as it is looked at:
// its first version, which every later one begins with
struct Attributes {
	std::uint32_t type;
	std::uint32_t size;
	std::uint64_t config;
	std::uint64_t sample_period;	// or sample_freq
	std::uint64_t sample_type;
	std::uint64_t read_format;
	std::uint64_t flags;		// the bit fields
	std::uint32_t wakeup_events;
	std::uint32_t bp_type;
	std::uint64_t config1;
};
static_assert(sizeof(Attributes) == 64);	// PERF_ATTR_SIZE_VER0

// type
constexpr std::uint32_t TYPE_HARDWARE = 0;
constexpr std::uint32_t TYPE_SOFTWARE = 1;
constexpr std::uint32_t TYPE_RAW = 4;
// config of TYPE_HARDWARE: PERF_COUNT_HW_*
constexpr std::uint64_t HW_CPU_CYCLES = 0;
constexpr std::uint64_t HW_INSTRUCTIONS = 1;
constexpr std::uint64_t HW_CACHE_REFERENCES = 2;
constexpr std::uint64_t HW_CACHE_MISSES = 3;
constexpr std::uint64_t HW_BRANCH_INSTRUCTIONS = 4;
constexpr std::uint64_t HW_BRANCH_MISSES = 5;
constexpr std::uint64_t HW_BUS_CYCLES = 6;
constexpr std::uint64_t HW_STALLED_CYCLES_FRONTEND = 7;
constexpr std::uint64_t HW_STALLED_CYCLES_BACKEND = 8;
constexpr std::uint64_t HW_REF_CPU_CYCLES = 9;
// config of TYPE_SOFTWARE: PERF_COUNT_SW_*, the clocks (in nanoseconds)
constexpr std::uint64_t SW_CPU_CLOCK = 0;
constexpr std::uint64_t SW_TASK_CLOCK = 1;
// flags
constexpr std::uint64_t DISABLED = 1u << 0;
constexpr std::uint64_t EXCLUDE_USER = 1u << 4;
constexpr std::uint64_t EXCLUDE_KERNEL = 1u << 5;
constexpr std::uint64_t ENABLE_ON_EXEC = 1u << 12;
constexpr std::uint64_t PRECISE_IP = 3u << 15;
// read_format
constexpr std::uint64_t FORMAT_TIME_ENABLED = 1;
constexpr std::uint64_t FORMAT_TIME_RUNNING = 2;
constexpr std::uint64_t FORMAT_ID = 4;
constexpr std::uint64_t FORMAT_GROUP = 8;
constexpr std::uint64_t FORMAT_LOST = 16;
constexpr std::uint64_t FORMATS = FORMAT_TIME_ENABLED | FORMAT_TIME_RUNNING | FORMAT_ID | FORMAT_GROUP | FORMAT_LOST;
// perf_event_open's flags
constexpr std::uint32_t FLAG_FD_CLOEXEC = 8;
// ioctl
constexpr std::uint32_t IOC_ENABLE = 0x2400;
constexpr std::uint32_t IOC_DISABLE = 0x2401;
constexpr std::uint32_t IOC_RESET = 0x2403;
constexpr std::uint32_t IOC_ID = 0x80082407;
constexpr std::uintptr_t IOC_FLAG_GROUP = 1;

// The events' numbers in AMD's (before family 17h) and Intel's
// architectural lists, as Linux takes them for TYPE_HARDWARE (its
// amd_perfmon_event_map and intel_perfmon_event_map); 0: none
constexpr std::uint64_t AMD_EVENTS[] = {0x0076, 0x00C0, 0x077D, 0x077E, 0x00C2, 0x00C3, 0, 0x00D0, 0x00D1, 0};
constexpr std::uint64_t INTEL_EVENTS[] = {0x003C, 0x00C0, 0x4F2E, 0x412E, 0x00C4, 0x00C5, 0x013C, 0, 0,
	perf::INTEL_REFERENCE_CYCLES};
static_assert(std::size(AMD_EVENTS) == HW_REF_CPU_CYCLES + 1 && std::size(INTEL_EVENTS) == HW_REF_CPU_CYCLES + 1);

enum class Source : std::uint8_t {
	COUNTER,	// a counter of perf's
	CLOCK,		// the time
};

struct Event {
	descriptors::OpenFile file;
	Source source;
	std::uint32_t counter;		// rdpmc's number (COUNTER)
	std::uint32_t cpu;		// whose counter it is
	std::uint64_t mask;		// the counter's width
	std::uint64_t read_format;
	std::uint64_t id;
	bool is_enabled;
	bool enables_on_exec;
	std::uint64_t counted;		// up to the last disable or reset
	std::uint64_t base;		// what the source said at the enable (or reset) since
	std::uint64_t time_enabled;	// nanoseconds, up to the last disable
	std::uint64_t enabled_at;
	descriptors::OpenFile leader;	// its group's first, itself if it leads
	std::vector<descriptors::OpenFile> members;	// a leader's others, in order
};

std::vector<Event> events;	// the open ones
std::uint64_t last_id = 0;

Event &event_of(const descriptors::OpenFile file)
{
	return *std::ranges::find(events, file, &Event::file);	// only for one of them
}

std::uint64_t nanoseconds()
{
	timespec now{};
	clock_gettime(CLOCK_MONOTONIC, &now);
	return static_cast<std::uint64_t>(now.tv_sec) * 1000000000u + static_cast<std::uint64_t>(now.tv_nsec);
}

std::uint64_t source_now(const Event &event)
{
	return event.source == Source::CLOCK ? nanoseconds() : __rdpmc(static_cast<int>(event.counter));
}

// Only on the processor whose counter it is
bool is_readable_here(const Event &event)
{
	return event.source == Source::CLOCK || cpus::current() == event.cpu;
}

std::uint64_t count_of(const Event &event)
{
	return event.counted + (event.is_enabled ? (source_now(event) - event.base) & event.mask : 0);
}

std::uint64_t time_of(const Event &event)
{
	return event.time_enabled + (event.is_enabled ? nanoseconds() - event.enabled_at : 0);
}

void enable(Event &event)
{
	if (!event.is_enabled) {
		event.base = source_now(event);
		event.enabled_at = nanoseconds();
		event.is_enabled = true;
	}
}

void disable(Event &event)
{
	if (event.is_enabled) {
		event.counted = count_of(event);
		event.time_enabled = time_of(event);
		event.is_enabled = false;
	}
}

void reset(Event &event)
{
	event.counted = 0;
	event.base = source_now(event);
}

// What perf's counter is to count, 0 for an event this processor hasn't
std::uint64_t selection_of(const Attributes &attributes, const perf::Vendor vendor)
{
	std::uint64_t event = 0;
	if (attributes.type == TYPE_RAW) {
		event = attributes.config & (perf::EVENT | perf::UNIT_MASK | perf::EDGE | perf::INVERT | perf::COUNTER_MASK
			| (vendor == perf::Vendor::AMD ? perf::AMD_EVENT_HIGH : 0));
		if (event != (attributes.config & ~(perf::COUNT_USER | perf::COUNT_KERNEL))) {
			return 0;	// bits this doesn't take (an interrupt, ...)
		}
	} else if (attributes.config <= HW_REF_CPU_CYCLES) {
		event = (vendor == perf::Vendor::AMD ? AMD_EVENTS : INTEL_EVENTS)[attributes.config];
	}
	if (event == 0 && attributes.type != TYPE_RAW) {
		return 0;
	}
	return event | ((attributes.flags & EXCLUDE_USER) == 0 ? perf::COUNT_USER : 0)
		| ((attributes.flags & EXCLUDE_KERNEL) == 0 ? perf::COUNT_KERNEL : 0);
}

ssize_t event_read(const descriptors::OpenFile file, const std::span<char> into)
{
	const auto &event = event_of(file);
	if (!is_readable_here(event)) {
		return descriptors::failed(EIO);	// another processor's counter (a thread elsewhere)
	}
	std::vector<std::uint64_t> values;
	const auto time = time_of(event_of(event.leader));
	if ((event.read_format & FORMAT_GROUP) != 0) {
		const auto &leader = event_of(event.leader);
		values.push_back(1 + leader.members.size());
		if ((event.read_format & FORMAT_TIME_ENABLED) != 0) {
			values.push_back(time);
		}
		if ((event.read_format & FORMAT_TIME_RUNNING) != 0) {
			values.push_back(time);	// never shares its counter with others in turn
		}
		std::vector<descriptors::OpenFile> group{event.leader};
		group.insert(group.end(), leader.members.begin(), leader.members.end());
		for (const auto member : group) {
			const auto &one = event_of(member);
			if (!is_readable_here(one)) {
				return descriptors::failed(EIO);
			}
			values.push_back(count_of(one));
			if ((event.read_format & FORMAT_ID) != 0) {
				values.push_back(one.id);
			}
			if ((event.read_format & FORMAT_LOST) != 0) {
				values.push_back(0);
			}
		}
	} else {
		values.push_back(count_of(event));
		if ((event.read_format & FORMAT_TIME_ENABLED) != 0) {
			values.push_back(time_of(event));
		}
		if ((event.read_format & FORMAT_TIME_RUNNING) != 0) {
			values.push_back(time_of(event));
		}
		if ((event.read_format & FORMAT_ID) != 0) {
			values.push_back(event.id);
		}
		if ((event.read_format & FORMAT_LOST) != 0) {
			values.push_back(0);
		}
	}
	const auto size = values.size() * sizeof(std::uint64_t);
	if (into.size() < size) {
		return descriptors::failed(ENOSPC);	// Linux's answer to a buffer too small
	}
	memcpy(into.data(), values.data(), size);
	return static_cast<ssize_t>(size);
}

ssize_t event_write(descriptors::OpenFile, std::span<const char>)
{
	return descriptors::failed(EINVAL);
}

int event_close(const descriptors::OpenFile file)
{
	const auto found = std::ranges::find(events, file, &Event::file);
	if (found == events.end()) {
		return 0;
	}
	auto &event = *found;
	if (event.source == Source::COUNTER) {
		static_cast<void>(perf::release(event.cpu, event.counter));
	}
	if (event.leader != file) {
		std::erase(event_of(event.leader).members, file);
	} else {
		for (const auto member : event.members) {
			event_of(member).leader = member;	// each on its own, as on Linux
		}
	}
	events.erase(found);
	return 0;
}

int event_status(descriptors::OpenFile, struct stat *status)
{
	memset(status, 0, sizeof(*status));
	status->st_mode = S_IRUSR | S_IWUSR;	// no file type: Linux's anonymous inode
	return 0;
}

short event_readiness(descriptors::OpenFile, short)
{
	return 0;	// no samples to wait for
}

constinit const descriptors::Operations OPERATIONS{
	.read = event_read,
	.write = event_write,
	.close = event_close,
	.seek = nullptr,
	.status = event_status,
	.access_mode = [](descriptors::OpenFile) { return O_RDWR; },
	.readiness = event_readiness,
	.is_terminal = nullptr,
	.wait_on = nullptr,
};

const perf::Info &counters()
{
	static const perf::Info info = [] {
		perf::Info found{};
		if (!qos::runtime::has_module("perf") || !perf::info(found)) {
			found.vendor = perf::Vendor::NONE;
		}
		return found;
	}();
	return info;
}

std::uint64_t mask_of(const std::uint32_t counter)
{
	const auto &info = counters();
	const bool is_fixed = (counter & 0x40000000) != 0;	// Intel's fixed counters
	const auto bits = is_fixed ? info.fixed_bits : info.general_bits;
	return bits >= 64 ? ~std::uint64_t{0} : (std::uint64_t{1} << bits) - 1;
}

// Event's counter or clock, from attributes; 0 or minus Linux's error
std::int32_t choose_source(const Attributes &attributes, Event &event)
{
	if (attributes.type == TYPE_SOFTWARE) {
		if (attributes.config != SW_CPU_CLOCK && attributes.config != SW_TASK_CLOCK) {
			return -ENOENT;
		}
		event.source = Source::CLOCK;
		event.mask = ~std::uint64_t{0};
		return 0;
	}
	if (attributes.type != TYPE_HARDWARE && attributes.type != TYPE_RAW) {
		return -ENOENT;	// cache events, tracepoints, breakpoints: none here
	}
	const auto vendor = counters().vendor;
	if (vendor == perf::Vendor::NONE) {
		return -ENOENT;
	}
	if ((attributes.flags & (EXCLUDE_USER | EXCLUDE_KERNEL)) == (EXCLUDE_USER | EXCLUDE_KERNEL)) {
		return -EINVAL;
	}
	const auto selection = selection_of(attributes, vendor);
	if (selection == 0) {
		return attributes.type == TYPE_RAW ? -EINVAL : -ENOENT;
	}
	const auto counter = perf::claim(selection);
	if (counter == perf::NO_COUNTER) {
		return -translation::linux_error(ENOSPC);	// all of this processor's counters count something else
	}
	event.source = Source::COUNTER;
	event.counter = counter;
	event.mask = mask_of(counter);
	return 0;
}

} // namespace linux_layer::perf_events::detail

namespace linux_layer::perf_events {

std::int32_t open(const void *const attributes_at, const std::int32_t pid, const std::int32_t cpu, const std::int32_t group,
	const std::uint32_t flags)
{
	namespace detail = linux_layer::perf_events::detail;
	namespace descriptors = qos::posix::descriptors;
	detail::Attributes attributes{};
	memcpy(&attributes, attributes_at, sizeof(attributes));
	if (attributes.size != 0 && attributes.size < sizeof(attributes)) {
		return -translation::linux_error(E2BIG);
	}
	if ((flags & ~detail::FLAG_FD_CLOEXEC) != 0 || (attributes.read_format & ~detail::FORMATS) != 0) {
		return -EINVAL;
	}
	// This program's own counting only: on its own processor (the counters are
	// that processor's), no samples
	if (pid != 0 && pid != getpid()) {
		return -translation::linux_error(ESRCH);
	}
	if (cpu != -1 && cpu != 0) {	// 0: the one processor the program sees (sched_getaffinity, getcpu)
		return -EINVAL;
	}
	if (attributes.sample_period != 0 || (attributes.flags & detail::PRECISE_IP) != 0) {
		return -translation::linux_error(EOPNOTSUPP);
	}
	auto leader = descriptors::OpenFile::NONE;
	if (group != -1) {
		if (!is_event(static_cast<std::uint32_t>(group))) {
			return -EBADF;
		}
		leader = detail::event_of(descriptors::open_file_of(group)).leader;
	}
	detail::Event event{};
	event.cpu = cpus::current();
	event.read_format = attributes.read_format;
	event.enables_on_exec = (attributes.flags & detail::ENABLE_ON_EXEC) != 0;
	if (const auto error = detail::choose_source(attributes, event); error != 0) {
		return error;
	}
	const int descriptor = descriptors::allocate(detail::OPERATIONS);
	if (descriptor < 0) {
		const auto error = errno;
		if (event.source == detail::Source::COUNTER) {
			static_cast<void>(perf::release(event.cpu, event.counter));
		}
		return -translation::linux_error(error);
	}
	const auto file = descriptors::open_file_of(descriptor);
	event.file = file;
	event.id = ++detail::last_id;
	event.leader = leader != descriptors::OpenFile::NONE ? leader : file;
	auto &placed = detail::events.emplace_back(std::move(event));
	if (placed.leader != file) {
		detail::event_of(placed.leader).members.push_back(file);
	}
	if ((attributes.flags & detail::DISABLED) == 0) {
		detail::enable(placed);
	}
	if ((flags & detail::FLAG_FD_CLOEXEC) != 0) {
		static_cast<void>(files::control(static_cast<std::uint32_t>(descriptor), F_SETFD, FD_CLOEXEC));
	}
	return descriptor;
}

bool is_event(const std::uint32_t descriptor)
{
	return qos::posix::descriptors::operations_of(static_cast<int>(descriptor)) == &detail::OPERATIONS;
}

std::int32_t control(const std::uint32_t descriptor, const std::uint32_t request, void *const argument)
{
	namespace detail = linux_layer::perf_events::detail;
	const auto file = qos::posix::descriptors::open_file_of(static_cast<int>(descriptor));
	auto &event = detail::event_of(file);
	if (request == detail::IOC_ID) {
		memcpy(argument, &event.id, sizeof(event.id));
		return 0;
	}
	void (*action)(detail::Event &) = nullptr;
	switch (request) {
	case detail::IOC_ENABLE: action = detail::enable; break;
	case detail::IOC_DISABLE: action = detail::disable; break;
	case detail::IOC_RESET: action = detail::reset; break;
	default: return -ENOTTY;
	}
	std::vector<detail::Event *> concerned{&event};
	if (reinterpret_cast<std::uintptr_t>(argument) == detail::IOC_FLAG_GROUP) {
		auto &leader = detail::event_of(event.leader);
		concerned = {&leader};
		for (const auto member : leader.members) {
			concerned.push_back(&detail::event_of(member));
		}
	}
	for (auto *one : concerned) {
		if (!detail::is_readable_here(*one)) {
			return -translation::linux_error(EIO);
		}
	}
	for (auto *one : concerned) {
		action(*one);
	}
	return 0;
}

void enable_for_exec()
{
	for (auto &event : detail::events) {
		if (event.enables_on_exec && detail::is_readable_here(event)) {
			detail::enable(event);
		}
	}
}

} // namespace linux_layer::perf_events
