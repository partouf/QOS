#include "listing.h"

#include "qos/runtime/print.h"

#include <smb2/libsmb2-share-enum.h>
#include <smb2/libsmb2-raw.h>

#include <time.h>

#include <algorithm>
#include <cstdint>
#include <string_view>
#include <vector>

namespace smb::listing::detail {

// A name from the server as the terminal may have it: no control characters
std::string printable(const char *name)
{
	std::string text{name != nullptr ? name : ""};
	std::ranges::replace_if(text, [](const char c) { return static_cast<unsigned char>(c) < ' ' || c == '\x7F'; }, '?');
	return text;
}

std::string_view kind_of(const std::uint32_t type)
{
	switch (type & 3) {
	case SMB2_SHARE_TYPE_DISKTREE: return "files";
	case SMB2_SHARE_TYPE_PRINTQ: return "printer";
	case SMB2_SHARE_TYPE_DEVICE: return "device";
	default: return "ipc";
	}
}

struct Entry {
	std::string name;
	bool is_directory;
	std::uint64_t size;
	std::uint64_t changed;	// seconds since 1970
};

std::string date_of(const std::uint64_t seconds)
{
	const auto time = static_cast<time_t>(seconds);
	tm parts;
	char text[20];
	if (gmtime_r(&time, &parts) == nullptr || strftime(text, sizeof(text), "%Y-%m-%d %H:%M", &parts) == 0) {
		return "?";
	}
	return text;
}

} // namespace smb::listing::detail

namespace smb {

bool list_shares(const Connection &connection)
{
	namespace detail = listing::detail;
	auto *const reply = smb2_share_enum_sync(connection.context(), SMB2_SHARE_INFO_1);
	if (reply == nullptr) {
		return false;
	}
	for (std::uint32_t i = 0; i < reply->entries_read; ++i) {
		const auto &share = reply->share_info.info_1[i];
		qos::runtime::println("{:<24} {:<8} {}", detail::printable(share.netname), detail::kind_of(share.type),
			detail::printable(share.remark));
	}
	smb2_free_data(connection.context(), reply);
	return true;
}

bool list_directory(const Connection &connection, const std::string &path)
{
	namespace detail = listing::detail;
	auto *const directory = smb2_opendir(connection.context(), path.c_str());
	if (directory == nullptr) {
		return false;
	}
	std::vector<detail::Entry> entries;
	while (const auto *entry = smb2_readdir(connection.context(), directory)) {
		const std::string_view name{entry->name};
		if (name != "." && name != "..") {
			entries.push_back({detail::printable(entry->name), entry->st.smb2_type == SMB2_TYPE_DIRECTORY, entry->st.smb2_size,
				entry->st.smb2_mtime});
		}
	}
	smb2_closedir(connection.context(), directory);
	std::ranges::sort(entries, {}, &detail::Entry::name);
	for (const auto &entry : entries) {
		if (entry.is_directory) {
			qos::runtime::println("{:>12} {} {}/", "-", detail::date_of(entry.changed), entry.name);
		} else {
			qos::runtime::println("{:>12} {} {}", entry.size, detail::date_of(entry.changed), entry.name);
		}
	}
	return true;
}

} // namespace smb
