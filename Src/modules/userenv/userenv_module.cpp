// The ring 0 module userenv: environment groups, each with variables and a
// working directory, shared by a program and the programs it starts
// (interface: qos/modules/userenv.h). The groups are in groups.cpp; this
// file checks that the caller is in the group it names (programs::current)
// and that a program joining its parent's group was started by it
// (programs::parent).
#include "groups.h"

#include "qos/modules/userenv.h"
#include "qos/abi/module_api.h"
#include "qos/modules/programs.h"

#include <cstdint>
#include <span>
#include <string_view>

namespace userenv::detail {

std::uint32_t init(const qos::module_api::Environment &)
{
	return groups::init() ? 0 : 1;
}

std::uint32_t index_of(const Group group)
{
	return static_cast<std::uint32_t>(group);
}

// Whether the calling program is in group; forgets the ended programs first
bool is_callers(const Group group)
{
	groups::forget_ended();
	return groups::is_member(programs::current(), index_of(group));
}

} // namespace userenv::detail

userenv::Group userenv::join(const std::uint32_t parent)
{
	groups::forget_ended();
	const auto program = programs::current();
	if (program == programs::NONE || (parent != programs::NONE && programs::parent(program) != parent)) {
		return Group::NONE;
	}
	return static_cast<Group>(groups::join(program, parent));
}

bool userenv::offer(const std::span<const char> variables, const std::string_view cwd)
{
	groups::forget_ended();
	const auto program = programs::current();
	return program != programs::NONE && groups::offer(program, variables, cwd);
}

bool userenv::is_offered()
{
	return groups::is_offered(programs::current());
}

bool userenv::withdraw()
{
	return groups::withdraw(programs::current());
}

std::uint32_t userenv::get_cwd(const Group group, const std::span<char> buffer)
{
	return detail::is_callers(group) ? groups::copy_cwd(detail::index_of(group), buffer) : FAILED;
}

bool userenv::set_cwd(const Group group, const std::string_view cwd)
{
	return detail::is_callers(group) && groups::set_cwd(detail::index_of(group), cwd);
}

bool userenv::set_var(const Group group, const std::string_view key, const std::string_view value)
{
	return detail::is_callers(group) && groups::set_variable(detail::index_of(group), key, value);
}

bool userenv::unset_var(const Group group, const std::string_view key)
{
	return detail::is_callers(group) && groups::unset_variable(detail::index_of(group), key);
}

bool userenv::set_initial_var(const std::string_view key, const std::string_view value)
{
	return groups::set_initial_variable(key, value);
}

std::uint32_t userenv::get_vars(const Group group, const std::span<char> buffer)
{
	return detail::is_callers(group) ? groups::copy_variables(detail::index_of(group), buffer) : FAILED;
}

namespace userenv::detail {

constexpr qos::module_api::Export EXPORTS[] = {
	qos::module_api::export_function<userenv::join>("join"),
	qos::module_api::export_function<userenv::offer>("offer"),
	qos::module_api::export_function<userenv::is_offered>("is_offered"),
	qos::module_api::export_function<userenv::withdraw>("withdraw"),
	qos::module_api::export_function<userenv::get_cwd>("get_cwd"),
	qos::module_api::export_function<userenv::set_cwd>("set_cwd"),
	qos::module_api::export_function<userenv::set_var>("set_var"),
	qos::module_api::export_function<userenv::unset_var>("unset_var"),
	qos::module_api::export_function<userenv::get_vars>("get_vars"),
	qos::module_api::export_function<userenv::set_initial_var>("set_initial_var", qos::module_api::MODULES_ONLY),
};

} // namespace userenv::detail

QOS_MODULE("userenv", userenv::detail::EXPORTS, userenv::detail::init);
