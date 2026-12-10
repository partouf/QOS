// The environment: getenv, secure_getenv, setenv, unsetenv, putenv and
// environ, on the environment group's variables (module userenv,
// qos::runtime::userenv_group()), which the program shares with its
// starter and the programs it starts: a setenv here is also theirs, and
// getenv sees what they set. Keys are case-insensitive, as the group has
// them ("Path" finds "PATH").
//
// environ is a copy of the group's variables (picolibc's environ, for main's
// envp, Zig's start code and the programs that walk it), taken again when
// the group's variables have changed: at every getenv, and after each
// change made here. A copy is never freed, so what getenv returned stays
// valid (POSIX lets a later call overwrite it; programs keep it anyway).
// putenv copies the string: changing it later doesn't change the variable.
#include "environment.h"

#include "qos/modules/userenv.h"
#include "qos/runtime/program.h"

#include <errno.h>
#include <stdlib.h>

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

extern "C" char **environ;	// picolibc's

namespace qos::posix::environment::detail {

// One copy of the group's variables: "key=value\0" each, and environ's
// pointers into them (ending with nullptr)
struct Copy {
	std::string variables;
	std::vector<char *> pointers;
};

// Every copy taken, the last one environ's; never freed (see above)
std::vector<Copy *> copies;

// The group's variables now, "key=value\0" each; empty without a group
std::string variables_now()
{
	const auto group = qos::runtime::userenv_group();
	std::string variables(256, '\0');
	for (;;) {
		const auto size = userenv::get_vars(group, variables);
		if (size == userenv::FAILED) {
			return {};
		}
		if (size <= variables.size()) {
			variables.resize(size);
			return variables;
		}
		variables.resize(size);	// more than thought: again, in a buffer that fits
	}
}

// environ as the group's variables are now: a new copy if they changed
void refresh()
{
	auto variables = variables_now();
	if (!copies.empty() && copies.back()->variables == variables) {
		return;
	}
	auto *copy = new Copy{std::move(variables), {}};
	for (std::size_t at = 0; at < copy->variables.size(); at = copy->variables.find('\0', at) + 1) {
		copy->pointers.push_back(copy->variables.data() + at);
	}
	copy->pointers.push_back(nullptr);
	copies.push_back(copy);
	environ = copy->pointers.data();
}

constexpr char lowercase(const char c)
{
	return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
}

// Whether entry ("key=value") is the variable key, case ignored
bool is_variable(const std::string_view entry, const std::string_view key)
{
	if (entry.size() <= key.size() || entry[key.size()] != '=') {
		return false;
	}
	for (std::size_t i = 0; i < key.size(); ++i) {
		if (lowercase(entry[i]) != lowercase(key[i])) {
			return false;
		}
	}
	return true;
}

// A name setenv and unsetenv take: not empty, no '='
bool is_valid_name(const char *name)
{
	return name != nullptr && name[0] != '\0' && std::string_view{name}.find('=') == std::string_view::npos;
}

} // namespace qos::posix::environment::detail

namespace qos::posix::environment {

void load()
{
	detail::refresh();
}

} // namespace qos::posix::environment

char *getenv(const char *name)
{
	if (name == nullptr) {
		return nullptr;
	}
	qos::posix::environment::detail::refresh();
	const std::string_view key{name};
	for (char **entry = environ; entry != nullptr && *entry != nullptr; ++entry) {
		if (qos::posix::environment::detail::is_variable(*entry, key)) {
			return *entry + key.size() + 1;
		}
	}
	return nullptr;
}

// QOS has no set-user-ID programs: the same as getenv
char *secure_getenv(const char *name)
{
	return getenv(name);
}

int setenv(const char *name, const char *value, const int overwrite)
{
	if (!qos::posix::environment::detail::is_valid_name(name) || value == nullptr) {
		errno = EINVAL;
		return -1;
	}
	if (overwrite == 0 && getenv(name) != nullptr) {
		return 0;
	}
	if (!userenv::set_var(qos::runtime::userenv_group(), name, value)) {
		// too long, too many variables, or memory ran out in the module
		errno = ENOMEM;
		return -1;
	}
	qos::posix::environment::detail::refresh();
	return 0;
}

int unsetenv(const char *name)
{
	if (!qos::posix::environment::detail::is_valid_name(name)) {
		errno = EINVAL;
		return -1;
	}
	if (!userenv::unset_var(qos::runtime::userenv_group(), name)) {
		errno = ENOMEM;	// no group: nothing POSIX names fits better
		return -1;
	}
	qos::posix::environment::detail::refresh();
	return 0;
}

// "key=value" sets key; without '=' (as glibc) it unsets the variable
int putenv(char *string)
{
	if (string == nullptr) {
		errno = EINVAL;
		return -1;
	}
	const std::string_view text{string};
	const auto equals = text.find('=');
	if (equals == std::string_view::npos) {
		return unsetenv(string);
	}
	const std::string name{text.substr(0, equals)};
	return setenv(name.c_str(), string + equals + 1, 1);
}
