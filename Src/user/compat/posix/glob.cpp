// glob and globfree (<glob.h>, picolibc's declarations; picolibc has no
// glob): the paths that match a pattern, a component at a time. A
// component without *, ? or [ is taken as it is; one with them is matched
// against its directory's entries with fnmatch, a name starting with '.'
// only by a component that does too. GLOB_MARK, GLOB_NOCHECK, GLOB_NOSORT,
// GLOB_DOOFFS, GLOB_APPEND and GLOB_ERR (and the error function) as POSIX
// has them; the BSD extensions (GLOB_BRACE, GLOB_TILDE, GLOB_ALTDIRFUNC,
// ...) are not supported: such a pattern is matched as it is.
#include <dirent.h>
#include <errno.h>
#include <fnmatch.h>
#include <glob.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include <algorithm>
#include <string>
#include <string_view>
#include <vector>

namespace qos::posix::glob::detail {

using ErrorFunction = int (*)(const char *, int);

struct Search {
	int flags;
	ErrorFunction error_function;
	std::vector<std::string> found;
	bool has_failed;	// GLOB_ERR, or the error function said to stop
};

bool has_magic(const std::string_view component)
{
	return component.find_first_of("*?[") != std::string_view::npos;
}

bool is_directory(const std::string &path)
{
	struct stat status;
	return stat(path.c_str(), &status) == 0 && S_ISDIR(status.st_mode);
}

void add(Search &search, const std::string &path)
{
	search.found.push_back((search.flags & GLOB_MARK) != 0 && is_directory(path) ? path + "/" : path);
}

// A directory couldn't be read: carry on, unless GLOB_ERR or the error
// function says not to
void unreadable(Search &search, const std::string &directory)
{
	const int error = errno;
	if ((search.error_function != nullptr && search.error_function(directory.c_str(), error) != 0)
		|| (search.flags & GLOB_ERR) != 0) {
		search.has_failed = true;
	}
}

// The paths under base (empty, or ending with '/') that match rest
void expand(Search &search, const std::string &base, std::string_view rest)
{
	while (!rest.empty() && rest.front() == '/') {
		rest.remove_prefix(1);	// "a//b" is "a/b"
	}
	if (search.has_failed) {
		return;
	}
	if (rest.empty()) {
		add(search, base.empty() ? std::string{"."} : base);
		return;
	}
	const auto slash = rest.find('/');
	const std::string component{rest.substr(0, slash)};
	const auto remaining = slash == std::string_view::npos ? std::string_view{} : rest.substr(slash + 1);
	if (!has_magic(component)) {
		const auto path = base + component;
		if (remaining.empty()) {
			struct stat status;
			if (lstat(path.c_str(), &status) == 0) {
				add(search, path);
			}
		} else if (is_directory(path)) {
			expand(search, path + "/", remaining);
		}
		return;
	}
	const std::string directory = base.empty() ? std::string{"."} : base;
	DIR *entries = opendir(directory.c_str());
	if (entries == nullptr) {
		unreadable(search, directory);
		return;
	}
	std::vector<std::string> names;
	while (const dirent *entry = readdir(entries)) {
		const std::string_view name{entry->d_name};
		if (name == "." || name == ".." || (name.front() == '.' && component.front() != '.')) {
			continue;
		}
		if (fnmatch(component.c_str(), entry->d_name, FNM_PERIOD) == 0) {
			names.emplace_back(name);
		}
	}
	closedir(entries);
	for (const auto &name : names) {
		const auto path = base + name;
		if (remaining.empty()) {
			add(search, path);
		} else if (is_directory(path)) {
			expand(search, path + "/", remaining);
		}
	}
}

// found appended to pglob's list (strdup'd, the list ending with nullptr);
// false if memory runs out
bool append(glob_t &pglob, const std::vector<std::string> &found)
{
	const auto offsets = (pglob.gl_flags & GLOB_DOOFFS) != 0 ? static_cast<std::size_t>(pglob.gl_offs) : 0;
	const auto had = static_cast<std::size_t>(pglob.gl_pathc);
	auto **list = static_cast<char **>(realloc(pglob.gl_pathv, (offsets + had + found.size() + 1) * sizeof(char *)));
	if (list == nullptr) {
		return false;
	}
	if (pglob.gl_pathv == nullptr) {
		for (std::size_t i = 0; i < offsets; ++i) {
			list[i] = nullptr;
		}
	}
	pglob.gl_pathv = list;
	for (const auto &path : found) {
		char *copy = strdup(path.c_str());
		if (copy == nullptr) {
			list[offsets + pglob.gl_pathc] = nullptr;
			return false;
		}
		list[offsets + pglob.gl_pathc++] = copy;
	}
	list[offsets + pglob.gl_pathc] = nullptr;
	return true;
}

} // namespace qos::posix::glob::detail

int glob(const char *__restrict pattern, const int flags, int (*error_function)(const char *, int),
	glob_t *__restrict pglob)
{
	namespace detail = qos::posix::glob::detail;
	if ((flags & GLOB_APPEND) == 0) {
		pglob->gl_pathc = 0;
		pglob->gl_pathv = nullptr;
		if ((flags & GLOB_DOOFFS) == 0) {
			pglob->gl_offs = 0;
		}
	}
	pglob->gl_flags = flags;
	pglob->gl_errfunc = error_function;
	detail::Search search{flags, error_function, {}, false};
	const std::string_view text{pattern};
	if (!text.empty() && text.front() == '/') {
		detail::expand(search, "/", text.substr(1));
	} else {
		detail::expand(search, "", text);
	}
	if (search.has_failed) {
		return GLOB_ABEND;
	}
	if (search.found.empty()) {
		if ((flags & GLOB_NOCHECK) == 0) {
			pglob->gl_matchc = 0;
			return GLOB_NOMATCH;
		}
		search.found.emplace_back(text);
	} else if ((flags & GLOB_NOSORT) == 0) {
		std::sort(search.found.begin(), search.found.end());
	}
	pglob->gl_matchc = static_cast<int>(search.found.size());
	return detail::append(*pglob, search.found) ? 0 : GLOB_NOSPACE;
}

void globfree(glob_t *pglob)
{
	if (pglob->gl_pathv == nullptr) {
		return;
	}
	const auto offsets = (pglob->gl_flags & GLOB_DOOFFS) != 0 ? static_cast<std::size_t>(pglob->gl_offs) : 0;
	for (int i = 0; i < pglob->gl_pathc; ++i) {
		free(pglob->gl_pathv[offsets + i]);
	}
	free(pglob->gl_pathv);
	pglob->gl_pathv = nullptr;
	pglob->gl_pathc = 0;
}
