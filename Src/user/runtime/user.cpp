#include "qos/runtime/user.h"

#include "qos/modules/programs.h"
#include "qos/runtime/program.h"

#include <cstdint>
#include <span>

// 0 where QKernel hasn't it, for which its address has to come from the GOT
namespace programs {
[[gnu::weak, gnu::nodirect_extern_access]] bool user(std::uint32_t program, std::span<char> out, std::span<char> groups);
} // namespace programs

namespace qos::runtime {

namespace detail {

// The linker drops a library of which only weak imports are used, and the
// import with it (then always 0): this one, in every QKernel, keeps it
[[gnu::used, gnu::retain]] constexpr std::uint32_t (*KEEPS_LIBRARY)() = programs::places;

programs::User kernels_user(const std::span<std::uint32_t> groups)
{
	constexpr bool (*KERNELS)(std::uint32_t, std::span<char>, std::span<char>) = programs::user;
	programs::User found{};
	if (KERNELS == nullptr || !programs::user(program_number(), found, groups)) {
		return programs::User{};
	}
	return found;
}

} // namespace detail

User user()
{
	User result;
	auto found = detail::kernels_user({});
	result.groups.resize(found.group_count);
	if (found.group_count != 0) {
		found = detail::kernels_user(result.groups);
	}
	result.uid = found.uid;
	result.gid = found.gid;
	return result;
}

std::uint32_t user_id()
{
	return detail::kernels_user({}).uid;
}

std::uint32_t group_id()
{
	return detail::kernels_user({}).gid;
}

} // namespace qos::runtime
