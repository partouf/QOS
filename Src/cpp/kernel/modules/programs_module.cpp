// QKernel's module programs: program numbers, the end of a program and
// running one, for modules (interface qos/modules/programs.h). compile.sh makes its import
// library Output/libprograms.so from QKernel's objects.
#include "qos/kernel/programs.h"
#include "qos/kernel/cpu.h"
#include "qos/kernel/events.h"
#include "qos/abi/module_api.h"
#include "qos/modules/programs.h"
#include "qos/kernel/program.h"
#include "qos/kernel/symbols.h"
#include "qos/kernel/writable_code.h"
#include "qos/memory.h"
#include "qos/abi/arguments.h"
#include "qos/abi/syscall.h"

#include <cstdint>

std::uint32_t programs::places()
{
	return qos::programs::places();
}

bool programs::info(const std::uint32_t index, const std::span<char> out)
{
	Info found;
	if (out.size() != sizeof(found) || !qos::programs::describe(index, found)) {
		return false;
	}
	memcpy(out.data(), &found, sizeof(found));
	return true;
}

bool programs::origin(const std::uint32_t program, const std::span<char> out)
{
	Origin found;
	if (out.size() != sizeof(found) || !qos::programs::origin_of(program, found)) {
		return false;
	}
	memcpy(out.data(), &found, sizeof(found));
	return true;
}

bool programs::processors(const std::uint32_t program, const std::span<char> out)
{
	return out.size() == qos::cpu::count() && qos::programs::processors_of(program, out);
}

void programs::set_command(const std::string_view command)
{
	qos::programs::set_command(command);
}

bool programs::drop_jit()
{
	auto *const program = qos::program::caller();
	return program != nullptr && qos::writable_code::give_up(*program);
}

std::uint32_t programs::clearance(const std::uint32_t program)
{
	return program == NONE ? CLEARANCE_SYSTEM : qos::programs::clearance_of(program);
}

std::uint32_t programs::group(const std::uint32_t program)
{
	return clearance(program);
}

bool programs::user(const std::uint32_t program, const std::span<char> out, const std::span<char> groups)
{
	qos::users::User user;
	if (out.size() != sizeof(User) || (program != NONE && !qos::programs::user_of(program, user))) {
		return false;
	}
	const auto gids = qos::users::groups_of(user);
	const User found{user.uid, user.gid, static_cast<std::uint32_t>(gids.size())};
	memcpy(out.data(), &found, sizeof(found));
	memcpy(groups.data(), gids.data(), groups.size() < gids.size_bytes() ? groups.size() : gids.size_bytes());
	qos::users::release(user);
	return true;
}

std::uint32_t programs::parent(const std::uint32_t program)
{
	return qos::programs::parent_of(program);
}

std::uint32_t programs::family(const std::uint32_t program)
{
	return qos::programs::family_of(program);
}

std::uint32_t programs::current()
{
	const auto *program = qos::program::current();
	return program != nullptr ? program->number : NONE;
}

namespace programs::detail {

// Split texts that each end with a '\0' into views; how many, or -1 if
// there are more than max or the last one has no '\0'
std::int32_t unpack(const std::span<const char> packed, std::string_view *views, const std::uint32_t max)
{
	std::uint32_t count = 0;
	std::uint32_t start = 0;
	for (std::uint32_t i = 0; i < packed.size(); ++i) {
		if (packed[i] != '\0') {
			continue;
		}
		if (count == max) {
			return -1;
		}
		views[count++] = std::string_view{packed.data() + start, i - start};
		start = i + 1;
	}
	return start == packed.size() ? static_cast<std::int32_t>(count) : -1;
}

constexpr qos::module_api::Export EXPORTS[] = {
	qos::module_api::export_function<programs::current>("current", qos::module_api::MODULES_ONLY),
	qos::module_api::export_function<programs::group>("group"),	// deprecated: clearance
	qos::module_api::export_function<programs::clearance>("clearance"),	// only reads, as info: sbin/sudod's kill
	qos::module_api::export_function<static_cast<bool (*)(std::uint32_t, std::span<char>, std::span<char>)>(programs::user)>("user"),
	qos::module_api::export_function<programs::parent>("parent", qos::module_api::MODULES_ONLY),
	qos::module_api::export_function<programs::family>("family", qos::module_api::MODULES_ONLY),
	qos::module_api::export_function<static_cast<bool (*)(std::uint32_t, std::span<char>)>(programs::info)>("info"),
	qos::module_api::export_function<programs::places>("places"),
	qos::module_api::export_function<static_cast<bool (*)(std::uint32_t, std::span<char>)>(programs::origin)>("origin"),
	qos::module_api::export_function<programs::set_command>("set_command"),
	qos::module_api::export_function<programs::drop_jit>("drop_jit"),
	qos::module_api::export_function<static_cast<std::uint32_t (*)(std::uint32_t, std::string_view,
		std::span<const char>, std::span<const char>, std::uint32_t)>(programs::run)>("run", qos::module_api::MODULES_ONLY),
	qos::module_api::export_function<programs::processors>("processors"),
};

constexpr qos::module_api::ModuleInfo INFO{
	qos::module_api::MAGIC, qos::module_api::VERSION, qos::module_api::module_name("programs"),
	EXPORTS, sizeof(EXPORTS) / sizeof(EXPORTS[0]), nullptr};

std::uint32_t topic = qos::events::NONE;

} // namespace programs::detail

std::uint32_t programs::run(const std::uint32_t if_no_free_core, const std::string_view name,
	const std::span<const char> arguments, const std::span<const char> redirect, const std::uint32_t streams)
{
	if (if_no_free_core != static_cast<std::uint32_t>(IfNoFreeCore::DONT_RUN)
		&& if_no_free_core != static_cast<std::uint32_t>(IfNoFreeCore::WAIT)) {
		return FAILED;
	}
	std::string_view argument_views[qos::arguments::MAX_COUNT];
	const auto argument_count = detail::unpack(arguments, argument_views, qos::arguments::MAX_COUNT);
	std::string_view paths[3];
	const auto path_count = detail::unpack(redirect, paths, 3);
	if (argument_count < 0 || (path_count != 0 && path_count != 3)) {
		return FAILED;
	}
	qos::programs::Redirect redirect_to;
	if (path_count == 3) {
		redirect_to = qos::programs::Redirect{paths[0], paths[1], paths[2], (streams & APPEND) != 0};
	}
	redirect_to.terminal = streams & TERMINAL_BITS;
	const auto sharing = (streams & SHARING_BITS) >> SHARING_SHIFT;
	if (sharing > static_cast<std::uint32_t>(Sharing::ONLY)) {
		return FAILED;
	}
	redirect_to.sharing = static_cast<Sharing>(sharing);
	redirect_to.clearance = (streams & CLEARANCE_BITS) >> CLEARANCE_SHIFT;
	if (redirect_to.clearance > CLEARANCE_LOWEST) {
		return FAILED;
	}
	const auto code = qos::programs::run(static_cast<IfNoFreeCore>(if_no_free_core), name,
		std::span<const std::string_view>{argument_views, static_cast<std::uint32_t>(argument_count)}, redirect_to);
	return code == qos::syscall::ERROR ? FAILED : code;
}

namespace qos::programs {

QOS_CALL bool register_exports()
{
	::programs::detail::topic = qos::events::create_topic(::programs::TOPIC, qos::events::RING0, qos::events::MODULES_ONLY);
	return ::programs::detail::topic != qos::events::NONE
		&& qos::symbols::register_module(::programs::detail::INFO);
}

QOS_CALL void announce_end(const std::uint32_t number, const std::uint32_t exit_code)
{
	qos::events::publish(qos::events::RING0,
		::events::Event{::programs::detail::topic, ::programs::ENDED, number, 0, {exit_code, 0}});
}

} // namespace qos::programs
