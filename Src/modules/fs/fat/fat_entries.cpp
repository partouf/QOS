// What FAT16 and FAT32 share (see fat_entries.h)
#include "fat/fat_entries.h"
#include "qos/memory.h"
#include "qos/modules/uptime.h"

#include <memory>

namespace fs::fat::detail {

char to_lower(const char c)
{
	return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
}

bool equal_ignoring_case(const std::string_view a, const std::string_view b)
{
	if (a.size() != b.size()) {
		return false;
	}
	for (std::uint32_t i = 0; i < a.size(); ++i) {
		if (to_lower(a[i]) != to_lower(b[i])) {
			return false;
		}
	}
	return true;
}

constexpr std::uint8_t checksum_of(const char *name)
{
	std::uint8_t sum = 0;
	for (std::uint32_t i = 0; i < 11; ++i) {
		sum = static_cast<std::uint8_t>(((sum & 1) << 7) + (sum >> 1) + static_cast<std::uint8_t>(name[i]));
	}
	return sum;
}
static_assert(checksum_of("ALONGF~1TXT") == 0x02);	// as mtools wrote it (tools/make_fat16.sh)

} // namespace fs::fat::detail

namespace fs::fat {

std::uint8_t short_name_checksum(const char *name)
{
	return detail::checksum_of(name);
}

void LongName::add(const LongNameEntry &part)
{
	const std::uint32_t order = part.order & LONG_NAME_ORDER_MASK;
	if ((part.order & LONG_NAME_LAST) != 0) {
		if (order == 0 || order * LONG_NAME_CHARACTERS > LONG_NAME_MAX + LONG_NAME_CHARACTERS - 1) {
			expected_ = 0;
			return;
		}
		checksum_ = part.checksum;
		length_ = order * LONG_NAME_CHARACTERS;	// shortened at the 0x0000
		expected_ = order;
	} else if (expected_ == 0 || order != expected_ || part.checksum != checksum_) {
		expected_ = 0;
		return;
	}
	const std::uint8_t *pieces[3] = {part.name1, part.name2, part.name3};
	constexpr std::uint32_t COUNTS[3] = {sizeof(part.name1) / 2, sizeof(part.name2) / 2, sizeof(part.name3) / 2};
	std::uint32_t at = (order - 1) * LONG_NAME_CHARACTERS;
	for (std::uint32_t piece = 0; piece < 3; ++piece) {
		for (std::uint32_t i = 0; i < COUNTS[piece]; ++i, ++at) {
			const auto character = static_cast<std::uint16_t>(pieces[piece][2 * i] | (pieces[piece][2 * i + 1] << 8));
			if (character == 0x0000 && at < length_) {
				length_ = at;
			}
			if (at < length_ && at < LONG_NAME_MAX) {
				text_[at] = character >= 0x20 && character < 0x7F ? static_cast<char>(character) : '?';
			}
		}
	}
	--expected_;
	complete_ = expected_ == 0;
	if (!complete_) {
		return;
	}
	expected_ = 0;
}

bool LongName::take(const DirEntry &entry, Found &found)
{
	const bool belongs = complete_ && length_ > 0 && length_ <= LONG_NAME_MAX
		&& checksum_ == short_name_checksum(entry.name);
	complete_ = false;
	expected_ = 0;
	if (!belongs) {
		return false;
	}
	memcpy(found.name, text_, length_);
	found.name_length = length_;
	return true;
}

bool EntryCollector::take(const DirEntry &slot, const std::uint32_t sector, const std::uint32_t offset, Found &found)
{
	if (slot.name[0] == NAME_DELETED) {
		long_name_.reset();
		part_count_ = 0;
		return false;
	}
	if ((slot.attributes & ATTR_LONG_NAME_MASK) == ATTR_LONG_NAME) {
		// the same 32 bytes, as a long name's part from here on
		const auto &part = *std::start_lifetime_as<LongNameEntry>(static_cast<const void *>(&slot));
		long_name_.add(part);
		// where its parts are, for remove(): the part with LONG_NAME_LAST starts over
		if ((part.order & LONG_NAME_LAST) != 0) {
			part_count_ = 0;
		}
		if (part_count_ < LONG_NAME_PARTS) {
			part_sectors_[part_count_] = sector;
			part_offsets_[part_count_] = static_cast<std::uint16_t>(offset);
			++part_count_;
		}
		return false;
	}
	if ((slot.attributes & ATTR_VOLUME_ID) != 0 || slot.name[0] == NAME_DOT) {
		long_name_.reset();
		part_count_ = 0;
		return false;
	}
	found.entry = slot;
	found.cluster = (has_high_cluster_ ? static_cast<std::uint32_t>(slot.first_cluster_high) << 16 : 0) | slot.first_cluster;
	found.entry_sector = sector;
	found.entry_offset = offset;
	found.part_count = 0;
	if (long_name_.take(slot, found)) {
		found.part_count = part_count_;
		for (std::uint32_t i = 0; i < part_count_; ++i) {
			found.part_sectors[i] = part_sectors_[i];
			found.part_offsets[i] = part_offsets_[i];
		}
	} else {
		put_short_name(slot, found);
	}
	part_count_ = 0;
	return true;
}

void put_short_name(const DirEntry &entry, Found &found)
{
	std::uint32_t length = 0;
	const auto put_part = [&](const std::uint32_t from, const std::uint32_t size, const bool lower) {
		std::uint32_t end = from + size;
		while (end > from && entry.name[end - 1] == ' ') {
			--end;
		}
		for (std::uint32_t i = from; i < end; ++i) {
			char c = entry.name[i];
			if (i == 0 && c == NAME_KANJI_E5) {
				c = static_cast<char>(0xE5);
			}
			if (static_cast<std::uint8_t>(c) >= 0x80) {
				c = '?';
			}
			found.name[length++] = lower ? detail::to_lower(c) : c;
		}
		return end > from;
	};
	put_part(0, 8, (entry.case_flags & LOWER_CASE_NAME) != 0);
	if (entry.name[8] != ' ') {
		found.name[length++] = '.';
		put_part(8, 3, (entry.case_flags & LOWER_CASE_EXTENSION) != 0);
	}
	found.name_length = length;
}

NameMatcher::NameMatcher(const std::string_view name, const bool has_high_cluster)
	: name_{name}, has_high_cluster_{has_high_cluster}, may_be_short_{!name.empty() && name.size() <= 12}
{
}

void NameMatcher::reset()
{
	expected_ = 0;
	has_long_name_ = false;
	is_matching_ = false;
	part_count_ = 0;
}

void NameMatcher::start(const LongNameEntry &part)
{
	reset();
	const std::uint32_t order = part.order & LONG_NAME_ORDER_MASK;
	if (order == 0 || order * LONG_NAME_CHARACTERS > LONG_NAME_MAX + LONG_NAME_CHARACTERS - 1) {
		return;	// no long name (as LongName::add)
	}
	// the name's length: where its 0x0000 is in this, its last part
	const std::uint8_t *pieces[3] = {part.name1, part.name2, part.name3};
	constexpr std::uint32_t COUNTS[3] = {sizeof(part.name1) / 2, sizeof(part.name2) / 2, sizeof(part.name3) / 2};
	std::uint32_t length = order * LONG_NAME_CHARACTERS;
	std::uint32_t at = (order - 1) * LONG_NAME_CHARACTERS;
	for (std::uint32_t piece = 0; piece < 3 && length == order * LONG_NAME_CHARACTERS; ++piece) {
		for (std::uint32_t i = 0; i < COUNTS[piece]; ++i, ++at) {
			if ((pieces[piece][2 * i] | pieces[piece][2 * i + 1]) == 0) {
				length = at;
				break;
			}
		}
	}
	checksum_ = part.checksum;
	expected_ = order;
	has_long_name_ = length > 0 && length <= LONG_NAME_MAX;
	is_matching_ = has_long_name_ && length == name_.size();
}

void NameMatcher::compare(const LongNameEntry &part)
{
	const std::uint32_t order = part.order & LONG_NAME_ORDER_MASK;
	const std::uint8_t *pieces[3] = {part.name1, part.name2, part.name3};
	constexpr std::uint32_t COUNTS[3] = {sizeof(part.name1) / 2, sizeof(part.name2) / 2, sizeof(part.name3) / 2};
	std::uint32_t at = (order - 1) * LONG_NAME_CHARACTERS;
	for (std::uint32_t piece = 0; piece < 3 && is_matching_; ++piece) {
		for (std::uint32_t i = 0; i < COUNTS[piece] && at < name_.size(); ++i, ++at) {
			const auto character = static_cast<std::uint16_t>(pieces[piece][2 * i] | (pieces[piece][2 * i + 1] << 8));
			const char shown = character >= 0x20 && character < 0x7F ? static_cast<char>(character) : '?';
			if (character == 0x0000 || detail::to_lower(shown) != detail::to_lower(name_[at])) {
				is_matching_ = false;	// (a 0x0000 before the end: a broken name, not this one)
				break;
			}
			text_[at] = shown;
		}
	}
}

NameMatcher::Result NameMatcher::take(const DirEntry &slot, const std::uint32_t sector, const std::uint32_t offset,
	Found &found)
{
	if (slot.name[0] == NAME_DELETED) {
		reset();
		return Result::NOT_YET;
	}
	if ((slot.attributes & ATTR_LONG_NAME_MASK) == ATTR_LONG_NAME) {
		// the same 32 bytes, as a long name's part from here on
		const auto &part = *std::start_lifetime_as<LongNameEntry>(static_cast<const void *>(&slot));
		if ((part.order & LONG_NAME_LAST) != 0) {
			start(part);
		} else if (expected_ == 0 || (part.order & LONG_NAME_ORDER_MASK) != expected_ || part.checksum != checksum_) {
			reset();	// out of order: no long name (as LongName::add)
			return Result::NOT_YET;
		}
		if (expected_ == 0) {
			return Result::NOT_YET;
		}
		if (is_matching_) {
			compare(part);
		}
		if (part_count_ < LONG_NAME_PARTS) {
			part_sectors_[part_count_] = sector;
			part_offsets_[part_count_] = static_cast<std::uint16_t>(offset);
			++part_count_;
		}
		--expected_;
		return Result::NOT_YET;
	}
	if ((slot.attributes & ATTR_VOLUME_ID) != 0 || slot.name[0] == NAME_DOT) {
		reset();
		return Result::NOT_YET;
	}
	// an 8.3 entry: its long name counts if all parts came, in order, for it
	const bool is_complete = has_long_name_ && expected_ == 0 && part_count_ > 0
		&& checksum_ == short_name_checksum(slot.name);
	const bool by_long_name = is_complete && is_matching_;
	const std::uint32_t parts = part_count_;
	const std::uint32_t length = name_.size();
	reset();
	bool by_short_name = false;
	if (!by_long_name && may_be_short_) {
		put_short_name(slot, found);
		by_short_name = detail::equal_ignoring_case(found.name_view(), name_);
	}
	if (!by_long_name && !by_short_name) {
		return Result::NOT_YET;
	}
	if (by_short_name && is_complete) {
		return Result::BY_ALIAS;
	}
	found.entry = slot;
	found.cluster = (has_high_cluster_ ? static_cast<std::uint32_t>(slot.first_cluster_high) << 16 : 0) | slot.first_cluster;
	found.entry_sector = sector;
	found.entry_offset = offset;
	found.part_count = 0;
	if (by_long_name) {
		memcpy(found.name, text_, length);
		found.name_length = length;
		found.part_count = parts;
		for (std::uint32_t i = 0; i < parts; ++i) {
			found.part_sectors[i] = part_sectors_[i];
			found.part_offsets[i] = part_offsets_[i];
		}
	}
	return Result::FOUND;
}

bool is_named(const Found &found, const std::string_view part)
{
	Found short_form;
	put_short_name(found.entry, short_form);
	return detail::equal_ignoring_case(found.name_view(), part) || detail::equal_ignoring_case(short_form.name_view(), part);
}

bool make_short_name(const std::string_view name, char (&out)[11], std::uint8_t &case_flags)
{
	const auto dot = name.find('.');
	const auto base = name.substr(0, dot);
	const auto extension = dot == std::string_view::npos ? std::string_view{} : name.substr(dot + 1);
	if (base.empty() || base.size() > 8 || extension.size() > 3
		|| (dot != std::string_view::npos && (extension.empty() || extension.find('.') != std::string_view::npos))) {
		return false;
	}
	constexpr std::string_view ALLOWED_SYMBOLS = "!#$%&'()-@^_`{}~";
	case_flags = 0;
	const auto put_part = [&](const std::string_view part, char *to, const std::uint8_t lower_flag) {
		bool has_lower = false;
		bool has_upper = false;
		for (std::uint32_t i = 0; i < part.size(); ++i) {
			const char c = part[i];
			const bool is_lower = c >= 'a' && c <= 'z';
			const bool is_upper = c >= 'A' && c <= 'Z';
			const bool is_digit = c >= '0' && c <= '9';
			if (!is_lower && !is_upper && !is_digit && ALLOWED_SYMBOLS.find(c) == std::string_view::npos) {
				return false;
			}
			has_lower = has_lower || is_lower;
			has_upper = has_upper || is_upper;
			to[i] = is_lower ? static_cast<char>(c - 'a' + 'A') : c;
		}
		if (has_lower && has_upper) {
			return false;
		}
		if (has_lower) {
			case_flags = static_cast<std::uint8_t>(case_flags | lower_flag);
		}
		return true;
	};
	memcpy(out, "           ", sizeof(out));
	return put_part(base, out, LOWER_CASE_NAME) && put_part(extension, out + 8, LOWER_CASE_EXTENSION);
}

bool is_executable(const DirEntry &entry)
{
	return memcmp(entry.name + 8, EXECUTABLE_EXTENSION, sizeof(EXECUTABLE_EXTENSION)) == 0;
}

std::uint32_t clearance_of(const DirEntry &entry)
{
	if (is_module(entry)) {
		return CLEARANCE_MODULES;
	}
	const char third = entry.name[10];
	return is_executable(entry) && third >= '0' && third <= '9' ? static_cast<std::uint32_t>(third - '0') : CLEARANCE_DEFAULT;
}

bool is_module(const DirEntry &entry)
{
	return (entry.attributes & ATTR_SYSTEM) != 0;
}

bool is_valid_long_name(const std::string_view name)
{
	constexpr std::string_view FORBIDDEN = "\"*/:<>?\\|";
	if (name.empty() || name.size() > LONG_NAME_MAX || name == "." || name == ".." || name.back() == '.'
		|| name.back() == ' ') {
		return false;
	}
	for (const char c : name) {
		if (c < 0x20 || c > 0x7E || FORBIDDEN.find(c) != std::string_view::npos) {
			return false;
		}
	}
	return true;
}

std::uint32_t long_name_part_count(const std::string_view name)
{
	return static_cast<std::uint32_t>((name.size() + LONG_NAME_CHARACTERS - 1) / LONG_NAME_CHARACTERS);
}

LongNameEntry long_name_part(const std::string_view name, const std::uint32_t number, const std::uint32_t count,
	const std::uint8_t checksum)
{
	LongNameEntry part{};
	part.order = static_cast<std::uint8_t>(number | (number == count ? LONG_NAME_LAST : 0));
	part.attributes = ATTR_LONG_NAME;
	part.checksum = checksum;
	// 13 UCS-2 characters: the name's, then 0x0000 once, then 0xFFFF
	std::uint8_t characters[LONG_NAME_CHARACTERS * 2];
	const std::uint32_t first = (number - 1) * LONG_NAME_CHARACTERS;
	for (std::uint32_t i = 0; i < LONG_NAME_CHARACTERS; ++i) {
		const std::uint32_t at = first + i;
		const std::uint16_t value = at < name.size() ? static_cast<std::uint8_t>(name[at]) : at == name.size() ? 0x0000 : 0xFFFF;
		characters[2 * i] = static_cast<std::uint8_t>(value);
		characters[2 * i + 1] = static_cast<std::uint8_t>(value >> 8);
	}
	memcpy(part.name1, characters, sizeof(part.name1));
	memcpy(part.name2, characters + sizeof(part.name1), sizeof(part.name2));
	memcpy(part.name3, characters + sizeof(part.name1) + sizeof(part.name2), sizeof(part.name3));
	return part;
}

void make_alias(const std::string_view name, const std::uint32_t number, const bool executable, const char third,
	char (&out)[11])
{
	constexpr std::string_view ALLOWED_SYMBOLS = "!#$%&'()-@^_`{}~";
	const auto alias_character = [&](const char c) {
		if (c >= 'a' && c <= 'z') {
			return static_cast<char>(c - 'a' + 'A');
		}
		const bool is_allowed = (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || ALLOWED_SYMBOLS.find(c) != std::string_view::npos;
		return is_allowed ? c : '_';
	};
	memcpy(out, "           ", sizeof(out));
	const auto dot = name.rfind('.');
	const auto base = dot == std::string_view::npos || dot == 0 ? name : name.substr(0, dot);
	char tail[8];
	std::uint32_t tail_length = 0;
	for (std::uint32_t rest = number; rest != 0 && tail_length < 7; rest /= 10) {
		tail[tail_length++] = static_cast<char>('0' + rest % 10);
	}
	const std::uint32_t room = 8 - 1 - tail_length;
	std::uint32_t length = 0;
	for (std::uint32_t i = 0; i < base.size() && length < room; ++i) {
		if (base[i] != ' ' && base[i] != '.') {
			out[length++] = alias_character(base[i]);
		}
	}
	if (length == 0) {
		out[length++] = '_';
	}
	out[length++] = '~';
	while (tail_length != 0) {
		out[length++] = tail[--tail_length];
	}
	if (executable) {	// intentionally off-spec: the alias isn't the long name's (EXECUTABLE_EXTENSION)
		memcpy(out + 8, EXECUTABLE_EXTENSION, sizeof(EXECUTABLE_EXTENSION));
		out[10] = third;
	} else if (dot != std::string_view::npos && dot != 0) {
		const auto extension = name.substr(dot + 1);
		for (std::uint32_t i = 0, put = 0; i < extension.size() && put < 3; ++i) {
			if (extension[i] != ' ') {
				out[8 + put++] = alias_character(extension[i]);
			}
		}
		if (memcmp(out + 8, EXECUTABLE_EXTENSION, sizeof(EXECUTABLE_EXTENSION)) == 0) {
			out[9] = '_';	// not executable: never the mark ("notes.qx": Q_)
		}
	}
}

void split_path(const std::string_view path, std::string_view &parent, std::string_view &name)
{
	const auto slash = path.rfind('/');
	parent = slash == std::string_view::npos ? std::string_view{} : path.substr(0, slash);
	name = slash == std::string_view::npos ? path : path.substr(slash + 1);
}

Stamp stamp_of(const std::uint32_t utc_seconds)
{
	constexpr std::uint32_t SECONDS_PER_DAY = 86400;
	constexpr std::int64_t DAYS_TO_1980 = 3652;	// 1970-01-01 to 1980-01-01
	const std::int64_t days = utc_seconds / SECONDS_PER_DAY;
	if (days < DAYS_TO_1980) {
		return {EARLIEST_DATE, 0};
	}
	const std::uint32_t second_of_day = utc_seconds % SECONDS_PER_DAY;
	// Howard Hinnant's civil_from_days
	const std::int64_t z = days + 719468;
	const std::int64_t era = z / 146097;
	const std::int64_t day_of_era = z - era * 146097;
	const std::int64_t year_of_era = (day_of_era - day_of_era / 1460 + day_of_era / 36524 - day_of_era / 146096) / 365;
	const std::int64_t day_of_year = day_of_era - (365 * year_of_era + year_of_era / 4 - year_of_era / 100);
	const std::int64_t shifted_month = (5 * day_of_year + 2) / 153;
	const auto day = static_cast<std::uint32_t>(day_of_year - (153 * shifted_month + 2) / 5 + 1);
	const auto month = static_cast<std::uint32_t>(shifted_month < 10 ? shifted_month + 3 : shifted_month - 9);
	const auto year = static_cast<std::uint32_t>(year_of_era + era * 400 + (month <= 2 ? 1 : 0));
	if (year > 2107) {
		return {static_cast<std::uint16_t>((127u << 9) | (12u << 5) | 31u), static_cast<std::uint16_t>((23u << 11) | (59u << 5) | 29u)};
	}
	const auto hours = second_of_day / 3600;
	const auto minutes = second_of_day / 60 % 60;
	const auto seconds = second_of_day % 60;
	return {static_cast<std::uint16_t>((year - 1980) << 9 | month << 5 | day),
		static_cast<std::uint16_t>(hours << 11 | minutes << 5 | seconds / 2)};
}

std::uint32_t seconds_of(const std::uint16_t date, const std::uint16_t time)
{
	const std::int64_t year = 1980 + (date >> 9);
	const std::uint32_t month = date >> 5 & 0xF;
	const std::uint32_t day = date & 0x1F;
	if (month < 1 || month > 12 || day < 1) {
		return 0;
	}
	// Howard Hinnant's days_from_civil
	const std::int64_t y = year - (month <= 2 ? 1 : 0);
	const std::int64_t era = y / 400;
	const std::int64_t year_of_era = y - era * 400;
	const std::int64_t day_of_year = (153 * (month > 2 ? month - 3 : month + 9) + 2) / 5 + day - 1;
	const std::int64_t day_of_era = year_of_era * 365 + year_of_era / 4 - year_of_era / 100 + day_of_year;
	const std::int64_t days = era * 146097 + day_of_era - 719468;
	const std::uint32_t second_of_day = (time >> 11) * 3600 + (time >> 5 & 0x3F) * 60 + (time & 0x1F) * 2;
	return static_cast<std::uint32_t>(days * 86400 + second_of_day);
}

void stamp_made(DirEntry &entry)
{
	const auto now = stamp_of(uptime::utc_seconds());
	entry.created_date = entry.written_date = entry.accessed_date = now.date;
	entry.created_time = entry.written_time = now.time;
	entry.created_tenths = 0;
}

void stamp_written(DirEntry &entry)
{
	const auto now = stamp_of(uptime::utc_seconds());
	entry.written_date = entry.accessed_date = now.date;
	entry.written_time = now.time;
}

DirEntry new_directory_entry(const std::uint32_t cluster)
{
	DirEntry entry{};
	memset(entry.name, ' ', sizeof(entry.name));
	entry.attributes = ATTR_DIRECTORY;
	stamp_made(entry);
	entry.first_cluster = static_cast<std::uint16_t>(cluster & 0xFFFF);
	entry.first_cluster_high = static_cast<std::uint16_t>(cluster >> 16);
	return entry;
}

void new_directory_start(const std::uint32_t cluster, const std::uint32_t parent, std::uint8_t (&sector)[SECTOR_SIZE])
{
	memset(sector, 0, sizeof(sector));
	DirEntry dot = new_directory_entry(cluster);
	dot.name[0] = NAME_DOT;
	DirEntry dot_dot = new_directory_entry(parent);
	dot_dot.name[0] = NAME_DOT;
	dot_dot.name[1] = NAME_DOT;
	memcpy(sector, &dot, sizeof(dot));
	memcpy(sector + sizeof(DirEntry), &dot_dot, sizeof(dot_dot));
}

} // namespace fs::fat
