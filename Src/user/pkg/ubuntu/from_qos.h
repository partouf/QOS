#pragma once

// Ubuntu packages that are never installed: what they are for comes from
// QOS's own packages (the C library: one owner), or only their install
// scripts need them, which don't run. To the resolver they are there.

#include <algorithm>
#include <string_view>

namespace pkg::ubuntu {

struct FromQos {
	std::string_view name;
	std::string_view qos_package;	// the package that has it; empty: only scripts need it
};

constexpr FromQos FROM_QOS[] = {
	{"libc6", "linux-runtime"},
	{"libgcc-s1", "linux-gcc-runtime"},
	{"libstdc++6", "linux-gcc-runtime"},
	{"libatomic1", "linux-gcc-runtime"},
	{"gcc-14-base", {}},	// only a changelog
	{"adduser", {}},
	{"debconf", {}},
	{"dpkg", {}},
	{"init-system-helpers", {}},
	{"install-info", {}},
	{"libpam-systemd", {}},
	{"lsb-base", {}},
	{"systemd", {}},
	{"systemd-sysv", {}},
	{"sysvinit-utils", {}},
	{"ucf", {}},
};

constexpr const FromQos *from_qos(const std::string_view name)
{
	const auto *const found = std::ranges::find(FROM_QOS, name, &FromQos::name);
	return found == std::ranges::end(FROM_QOS) ? nullptr : found;
}

} // namespace pkg::ubuntu
