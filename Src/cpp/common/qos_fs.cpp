// FileSystem for the QOS format (see qos/storage/qos_fs.h)
#include "qos/storage/qos_fs.h"
#include "qos/memory.h"

#include <cstddef>
#include <cstdint>
#include <string_view>

namespace qos::storage {

bool QosFs::read_table_sector(const std::uint16_t sector, Sector &into)
{
	return sector != 0 && device_.read(sector - 1u, 1, into.bytes);
}

bool QosFs::TableWalk::next()
{
	if (read_ != 0) {
		if (table().extended != fs::FileTable::EXTENDED) {
			return false;
		}
		sector_ = table().next_sector;
		if (sector_ <= fs::SECTOR_ROOT || sector_ == mark_) {
			failed_ = true;
			return false;
		}
	}
	if (!fs_.read_table_sector(sector_, into_)) {
		failed_ = true;
		return false;
	}
	if (++read_ == next_mark_) {
		mark_ = sector_;
		next_mark_ *= 2;
	}
	return true;
}

bool QosFs::find_directory(const std::string_view name, std::uint16_t &table_sector, Sector &work)
{
	if (!read_table_sector(fs::SECTOR_VDIR, work)) {
		return false;
	}
	const auto &vdir = *reinterpret_cast<const fs::VdirTable *>(work.bytes);
	for (std::size_t i = 0; i < vdir.directory_count && i < fs::MAX_DIRECTORIES; ++i) {
		const auto &dir = vdir.directories[i];
		if (!name.empty() && dir.name_view() == name) {
			table_sector = dir.file_table_sector;
			return true;
		}
	}
	return false;
}

bool QosFs::locate(const std::string_view path, std::uint16_t &table_sector, std::uint32_t &index, Sector &table_data)
{
	const auto slash = path.find('/');
	table_sector = fs::SECTOR_ROOT;
	if (slash != std::string_view::npos && !find_directory(path.substr(0, slash), table_sector, table_data)) {
		return false;
	}
	const auto name = slash == std::string_view::npos ? path : path.substr(slash + 1);
	if (name.empty()) {
		return false;
	}
	TableWalk walk{*this, table_sector, table_data};
	while (walk.next()) {
		for (std::uint32_t i = 0; i < walk.table().count(); ++i) {
			if (walk.table().files[i].name_view() == name) {
				table_sector = walk.sector();
				index = i;
				return true;
			}
		}
	}
	return false;
}

bool QosFs::open(const std::string_view path, File &file)
{
	std::uint16_t table_sector = 0;
	std::uint32_t index = 0;
	Sector table;
	if (!locate(path, table_sector, index, table)) {
		return false;
	}
	const auto &entry = reinterpret_cast<const fs::FileTable *>(table.bytes)->files[index];
	file.size = entry.size;
	file.first_block = entry.sector - 1u;
	file.executable = (entry.attributes & fs::ATTR_EXECUTABLE) != 0;
	file.core = entry.attributes == fs::ATTR_CORE;
	file.module = (entry.attributes & fs::ATTR_MODULE) != 0;
	file.clearance = entry.clearance;
	return entry.sector != 0;
}

bool QosFs::read(const File &file, std::uint32_t offset, void *buffer, std::uint32_t count, std::uint32_t &done)
{
	done = 0;
	if (offset >= file.size) {
		return true;
	}
	if (count > file.size - offset) {
		count = file.size - offset;
	}
	auto *out = static_cast<std::uint8_t *>(buffer);
	Sector partial;
	while (done < count) {
		const std::uint32_t block = file.first_block + offset / fs::SECTOR_SIZE;
		const std::uint32_t within = offset % fs::SECTOR_SIZE;
		const std::uint32_t left = count - done;
		if (within == 0 && left >= fs::SECTOR_SIZE) {
			const std::uint32_t blocks = left / fs::SECTOR_SIZE;
			if (!device_.read(block, blocks, out + done)) {
				return false;
			}
			done += blocks * fs::SECTOR_SIZE;
			offset += blocks * fs::SECTOR_SIZE;
		} else {
			if (!device_.read(block, 1, partial.bytes)) {
				return false;
			}
			const std::uint32_t part = fs::SECTOR_SIZE - within < left ? fs::SECTOR_SIZE - within : left;
			memcpy(out + done, partial.bytes + within, part);
			done += part;
			offset += part;
		}
	}
	return true;
}

bool QosFs::write(const std::string_view path, const std::uint32_t offset, const void *buffer, std::uint32_t count,
	std::uint32_t &done)
{
	done = 0;
	const SpinLock::HoldKeepingInterrupts hold{write_lock_};
	std::uint16_t table_sector = 0;
	std::uint32_t index = 0;
	Sector work;
	if (!locate(path, table_sector, index, work)) {
		return false;
	}
	const auto entry = reinterpret_cast<const fs::FileTable *>(work.bytes)->files[index];	// a copy: work is reused
	const std::uint32_t sector = entry.sector;
	const std::uint32_t span = entry.span();
	if (entry.attributes == fs::ATTR_CORE || sector == 0 || offset > entry.size) {
		return false;
	}
	if (count > MAX_SIZE - offset) {
		count = MAX_SIZE - offset;
	}

	// Past its sectors: it grows in place if the sectors after it are free,
	// else it moves to a free run (one with as much again free after it if
	// there is one, so the next growth can stay in place), else what fits
	// in its last sector is written
	std::uint32_t first = sector;
	const std::uint32_t end = offset + count;
	const std::uint32_t needed = end / fs::SECTOR_SIZE + (end % fs::SECTOR_SIZE != 0 ? 1 : 0);
	if (needed > span) {
		std::uint32_t overlap_end = 0;
		bool failed = false;
		const bool grows_in_place = sector <= last_sector() && needed - 1 <= last_sector() - sector
			&& !find_overlap(sector + span, needed - span, overlap_end, failed);
		if (failed) {
			return false;
		}
		std::uint32_t moved_to = 0;
		if (grows_in_place) {
			// first stays: the sectors after it become the file's with the new size
		} else if ((needed <= last_sector() / 2 && find_free_run(2 * needed, moved_to)) || find_free_run(needed, moved_to)) {
			if (!copy_run(sector, moved_to, entry.size)) {
				return false;
			}
			first = moved_to;
		} else {
			count = static_cast<std::uint32_t>(std::uint64_t{span} * fs::SECTOR_SIZE - offset);
		}
	}

	// The data: whole sectors straight from buffer, partial ones read,
	// changed and written back through work
	const std::uint32_t location = first - 1u;
	const auto *in = static_cast<const std::uint8_t *>(buffer);
	std::uint32_t at = offset;
	while (done < count) {
		const std::uint32_t block = location + at / fs::SECTOR_SIZE;
		const std::uint32_t within = at % fs::SECTOR_SIZE;
		const std::uint32_t left = count - done;
		if (within == 0 && left >= fs::SECTOR_SIZE) {
			const std::uint32_t blocks = left / fs::SECTOR_SIZE;
			if (!device_.write(block, blocks, in + done)) {
				done = first != sector ? 0 : done;	// a move isn't switched to: the old entry holds
				return false;
			}
			done += blocks * fs::SECTOR_SIZE;
			at += blocks * fs::SECTOR_SIZE;
		} else {
			const std::uint32_t part = fs::SECTOR_SIZE - within < left ? fs::SECTOR_SIZE - within : left;
			if (!device_.read(block, 1, work.bytes)) {
				done = first != sector ? 0 : done;
				return false;
			}
			memcpy(work.bytes + within, in + done, part);
			if (!device_.write(block, 1, work.bytes)) {
				done = first != sector ? 0 : done;
				return false;
			}
			done += part;
			at += part;
		}
	}

	// Then the entry, if it grew or moved: after the data, so it never
	// covers bytes that aren't written yet, nor a run not yet filled
	if (offset + count > entry.size || first != sector) {
		if (!read_table_sector(table_sector, work)) {
			return false;
		}
		auto &changed = reinterpret_cast<fs::FileTable *>(work.bytes)->files[index];
		changed.size = offset + count > entry.size ? offset + count : entry.size;
		changed.sector = static_cast<std::uint16_t>(first);
		if (!device_.write(table_sector - 1u, 1, work.bytes)) {
			return false;
		}
	}
	return true;
}

bool QosFs::split(const std::string_view path, std::uint16_t &table_sector, std::string_view &name, Sector &work)
{
	const auto slash = path.find('/');
	table_sector = fs::SECTOR_ROOT;
	if (slash != std::string_view::npos && !find_directory(path.substr(0, slash), table_sector, work)) {
		return false;
	}
	name = slash == std::string_view::npos ? path : path.substr(slash + 1);
	return !name.empty() && name.size() <= fs::NAME_LENGTH && name.find('/') == std::string_view::npos
		&& name.find('\0') == std::string_view::npos;
}

bool QosFs::create(const std::string_view path, const std::uint8_t clearance)
{
	const SpinLock::HoldKeepingInterrupts hold{write_lock_};
	std::uint16_t table_sector = 0;
	std::string_view name;
	Sector work;
	std::uint16_t ignored = 0;
	std::uint32_t index = 0;
	if (!split(path, table_sector, name, work) || locate(path, ignored, index, work)
		|| (table_sector == fs::SECTOR_ROOT && find_directory(name, ignored, work))) {
		return false;
	}
	// no sectors yet: only where it starts growing (a free sector now)
	std::uint32_t first = 0;
	if (!find_free_run(1, first)) {
		return false;
	}
	fs::FileEntry entry{};
	memcpy(entry.name, name.data(), name.size());
	entry.clearance = clearance;
	entry.sector = static_cast<std::uint16_t>(first);
	return add_entry(table_sector, entry, work);
}

bool QosFs::add_entry(const std::uint16_t first_table, const fs::FileEntry &entry, Sector &work)
{
	TableWalk walk{*this, first_table, work};
	while (walk.next()) {
		auto &table = walk.table();
		if (table.count() < fs::MAX_FILES) {
			table.files[table.file_count] = entry;
			++table.file_count;
			return device_.write(walk.sector() - 1u, 1, work.bytes);
		}
	}
	std::uint32_t added = 0;
	if (walk.failed() || !find_free_run(1, added)) {
		return false;
	}
	work = {};
	walk.table().files[0] = entry;
	walk.table().file_count = 1;
	if (!device_.write(added - 1u, 1, work.bytes) || !read_table_sector(walk.sector(), work)) {
		return false;
	}
	walk.table().next_sector = static_cast<std::uint16_t>(added);
	walk.table().extended = fs::FileTable::EXTENDED;
	return device_.write(walk.sector() - 1u, 1, work.bytes);
}

bool QosFs::make_directory(const std::string_view name)
{
	const SpinLock::HoldKeepingInterrupts hold{write_lock_};
	Sector work;
	std::uint16_t ignored = 0;
	std::uint32_t index = 0;
	if (name.empty() || name.size() > fs::DIR_NAME_LENGTH || name.find('/') != std::string_view::npos
		|| name.find('\0') != std::string_view::npos || locate(name, ignored, index, work)
		|| find_directory(name, ignored, work)) {
		return false;
	}
	std::uint32_t table_sector = 0;
	if (!find_free_run(1, table_sector) || !read_table_sector(fs::SECTOR_VDIR, work)) {
		return false;
	}
	auto &vdir = *reinterpret_cast<fs::VdirTable *>(work.bytes);
	if (vdir.directory_count >= fs::MAX_DIRECTORIES) {
		return false;
	}
	Sector empty_table{};	// file_count 0
	if (!device_.write(table_sector - 1u, 1, empty_table.bytes)) {
		return false;
	}
	fs::DirEntry entry{};
	memcpy(entry.name, name.data(), name.size());
	entry.file_table_sector = static_cast<std::uint16_t>(table_sector);
	vdir.directories[vdir.directory_count] = entry;
	++vdir.directory_count;
	return device_.write(fs::SECTOR_VDIR - 1u, 1, work.bytes);
}

bool QosFs::remove_directory(const std::string_view name)
{
	const SpinLock::HoldKeepingInterrupts hold{write_lock_};
	std::uint16_t table_sector = 0;
	Sector work;
	if (!find_directory(name, table_sector, work)) {
		return false;
	}
	TableWalk walk{*this, table_sector, work};
	while (walk.next()) {
		if (walk.table().count() != 0) {
			return false;
		}
	}
	if (walk.failed() || !read_table_sector(fs::SECTOR_VDIR, work)) {
		return false;
	}
	auto &vdir = *reinterpret_cast<fs::VdirTable *>(work.bytes);
	const std::uint32_t count = vdir.directory_count < fs::MAX_DIRECTORIES ? vdir.directory_count : fs::MAX_DIRECTORIES;
	std::uint32_t index = 0;
	while (index < count && vdir.directories[index].name_view() != name) {
		++index;
	}
	if (index == count) {
		return false;
	}
	for (; index + 1 < count; ++index) {
		vdir.directories[index] = vdir.directories[index + 1];
	}
	vdir.directories[count - 1] = fs::DirEntry{};
	vdir.directory_count = static_cast<std::uint8_t>(count - 1);
	return device_.write(fs::SECTOR_VDIR - 1u, 1, work.bytes);
}

bool QosFs::set_flags(const std::string_view path, const std::uint8_t flags)
{
	const SpinLock::HoldKeepingInterrupts hold{write_lock_};
	std::uint16_t table_sector = 0;
	std::uint32_t index = 0;
	Sector table;
	if (!locate(path, table_sector, index, table)) {
		return false;
	}
	auto &entry = reinterpret_cast<fs::FileTable *>(table.bytes)->files[index];
	if (entry.attributes == fs::ATTR_CORE) {
		return false;
	}
	constexpr std::uint8_t CHANGEABLE = fs::ATTR_EXECUTABLE | fs::ATTR_MODULE;
	entry.attributes = static_cast<std::uint8_t>((entry.attributes & ~CHANGEABLE) | (flags & CHANGEABLE));
	return device_.write(table_sector - 1u, 1, table.bytes);
}

bool QosFs::truncate(const std::string_view path, const std::uint32_t size)
{
	const SpinLock::HoldKeepingInterrupts hold{write_lock_};
	std::uint16_t table_sector = 0;
	std::uint32_t index = 0;
	Sector table;
	if (!locate(path, table_sector, index, table)) {
		return false;
	}
	auto &entry = reinterpret_cast<fs::FileTable *>(table.bytes)->files[index];
	if (entry.attributes == fs::ATTR_CORE || size > entry.size) {
		return false;
	}
	if (size == entry.size) {
		return true;
	}
	entry.size = size;
	return device_.write(table_sector - 1u, 1, table.bytes);
}

bool QosFs::remove(const std::string_view path)
{
	const SpinLock::HoldKeepingInterrupts hold{write_lock_};
	std::uint16_t table_sector = 0;
	std::uint32_t index = 0;
	Sector work;
	if (!locate(path, table_sector, index, work)) {
		return false;
	}
	auto &table = *reinterpret_cast<fs::FileTable *>(work.bytes);
	if (table.files[index].attributes == fs::ATTR_CORE) {
		return false;
	}
	take_out(table, index);
	return device_.write(table_sector - 1u, 1, work.bytes);
}

void QosFs::take_out(fs::FileTable &table, const std::uint32_t index)
{
	const std::uint32_t count = table.count();
	for (std::uint32_t i = index; i + 1 < count; ++i) {
		table.files[i] = table.files[i + 1];
	}
	table.files[count - 1] = fs::FileEntry{};
	table.file_count = static_cast<std::uint8_t>(count - 1);
}

bool QosFs::rename(const std::string_view from, const std::string_view to)
{
	const SpinLock::HoldKeepingInterrupts hold{write_lock_};
	std::uint16_t from_sector = 0;
	std::uint32_t from_index = 0;
	Sector from_table;
	std::uint16_t to_directory = 0;
	std::string_view name;
	Sector to_table;
	std::uint16_t to_sector = 0;
	std::uint32_t to_index = 0;
	if (!locate(from, from_sector, from_index, from_table) || !split(to, to_directory, name, to_table)
		|| (to_directory == fs::SECTOR_ROOT && find_directory(name, to_sector, to_table))) {
		return false;
	}
	auto &source = *reinterpret_cast<fs::FileTable *>(from_table.bytes);
	fs::FileEntry entry = source.files[from_index];
	if (entry.attributes == fs::ATTR_CORE) {
		return false;
	}
	memset(entry.name, 0, sizeof(entry.name));
	memcpy(entry.name, name.data(), name.size());
	// a file by the new name: replaced (unless it is this one)
	const bool replaces = locate(to, to_sector, to_index, to_table);
	auto &target = *reinterpret_cast<fs::FileTable *>(to_table.bytes);
	if (replaces && target.files[to_index].attributes == fs::ATTR_CORE) {
		return false;
	}
	const auto directory_of = [](const std::string_view path) {
		const auto slash = path.find('/');
		return slash == std::string_view::npos ? std::string_view{} : path.substr(0, slash);
	};
	if (replaces ? to_sector == from_sector : directory_of(from) == directory_of(to)) {
		// one table: the entry renamed, the replaced one taken out
		source.files[from_index] = entry;
		if (replaces && to_index != from_index) {
			take_out(source, to_index);
		}
		return device_.write(from_sector - 1u, 1, from_table.bytes);
	}
	// another table: the new entry first, then out of the old one
	if (replaces) {
		target.files[to_index] = entry;
		if (!device_.write(to_sector - 1u, 1, to_table.bytes)) {
			return false;
		}
	} else if (!add_entry(to_directory, entry, to_table)) {
		return false;
	}
	take_out(source, from_index);
	return device_.write(from_sector - 1u, 1, from_table.bytes);
}

bool QosFs::find_overlap(const std::uint32_t first, const std::uint32_t count, std::uint32_t &overlap_end, bool &failed)
{
	const std::uint32_t end = first + count;
	failed = false;
	overlap_end = 0;
	const auto take = [&](const std::uint32_t run_first, const std::uint32_t run_count) {
		if (run_first != 0 && run_first < end && run_first + run_count > first && run_first + run_count > overlap_end) {
			overlap_end = run_first + run_count;
		}
	};
	take(fs::SECTOR_BOOT, fs::SECTOR_ROOT);	// sectors 1-3: boot sector, VDIR, root table
	Sector vdir_sector;
	Sector table_sector;
	if (!read_table_sector(fs::SECTOR_VDIR, vdir_sector)) {
		failed = true;
		return false;
	}
	const auto &vdir = *reinterpret_cast<const fs::VdirTable *>(vdir_sector.bytes);
	const std::uint32_t directories = vdir.directory_count < fs::MAX_DIRECTORIES ? vdir.directory_count : fs::MAX_DIRECTORIES;
	for (std::uint32_t d = 0; d <= directories; ++d) {	// the root's table, then each directory's
		const std::uint16_t sector = d == 0 ? fs::SECTOR_ROOT : vdir.directories[d - 1].file_table_sector;
		TableWalk walk{*this, sector, table_sector};
		while (walk.next()) {
			take(walk.sector(), 1);
			for (std::uint32_t i = 0; i < walk.table().count(); ++i) {
				take(walk.table().files[i].sector, walk.table().files[i].span());
			}
		}
		if (walk.failed()) {
			failed = true;
			return false;
		}
	}
	return overlap_end != 0;
}

bool QosFs::free_sectors(std::uint32_t &free)
{
	// files and tables never overlap: the used sectors are the sum of the runs
	std::uint32_t used = fs::SECTOR_ROOT;	// sectors 1-3: boot sector, VDIR, root table
	Sector vdir_sector;
	Sector table_sector;
	if (!read_table_sector(fs::SECTOR_VDIR, vdir_sector)) {
		return false;
	}
	const auto &vdir = *reinterpret_cast<const fs::VdirTable *>(vdir_sector.bytes);
	const std::uint32_t directories = vdir.directory_count < fs::MAX_DIRECTORIES ? vdir.directory_count : fs::MAX_DIRECTORIES;
	for (std::uint32_t d = 0; d <= directories; ++d) {	// the root's table, then each directory's
		const std::uint16_t sector = d == 0 ? fs::SECTOR_ROOT : vdir.directories[d - 1].file_table_sector;
		TableWalk walk{*this, sector, table_sector};
		while (walk.next()) {
			used += walk.sector() == fs::SECTOR_ROOT ? 0 : 1;	// the root's first table is counted already
			for (std::uint32_t i = 0; i < walk.table().count(); ++i) {
				used += walk.table().files[i].sector != 0 ? walk.table().files[i].span() : 0;
			}
		}
		if (walk.failed()) {
			return false;
		}
	}
	const auto total = last_sector();
	free = used < total ? total - used : 0;
	return true;
}

std::uint32_t QosFs::last_sector() const
{
	// QOS sector n is block n - 1: the last one is block_count()
	return device_.block_count() < fs::MAX_SECTOR ? device_.block_count() : fs::MAX_SECTOR;
}

bool QosFs::find_free_run(const std::uint32_t count, std::uint32_t &first)
{
	const std::uint32_t last = last_sector();
	std::uint32_t candidate = fs::SECTOR_BOOT;
	while (count != 0 && candidate + count - 1 <= last) {	// each time past a used run
		std::uint32_t overlap_end = 0;
		bool failed = false;
		if (!find_overlap(candidate, count, overlap_end, failed)) {
			if (failed) {
				return false;
			}
			first = candidate;
			return true;
		}
		candidate = overlap_end;
	}
	return false;
}

bool QosFs::copy_run(const std::uint32_t from, const std::uint32_t to, const std::uint32_t size)
{
	Sector work;
	for (std::uint32_t i = 0; i * fs::SECTOR_SIZE < size; ++i) {
		if (!device_.read(from - 1u + i, 1, work.bytes) || !device_.write(to - 1u + i, 1, work.bytes)) {
			return false;
		}
	}
	return true;
}

bool QosFs::write_run(const std::uint32_t first, const std::uint8_t *buffer, const std::uint32_t count)
{
	const std::uint32_t whole = count / fs::SECTOR_SIZE;
	const std::uint32_t tail = count % fs::SECTOR_SIZE;
	if (whole > 0 && !device_.write(first - 1u, whole, buffer)) {
		return false;
	}
	if (tail == 0) {
		return true;
	}
	Sector last{};
	memcpy(last.bytes, buffer + whole * fs::SECTOR_SIZE, tail);
	return device_.write(first - 1u + whole, 1, last.bytes);
}

bool QosFs::run_holds(const std::uint32_t first, const std::uint8_t *buffer, const std::uint32_t count)
{
	const std::uint32_t sectors = count / fs::SECTOR_SIZE + (count % fs::SECTOR_SIZE != 0 ? 1 : 0);
	Sector pair[2];
	for (std::uint32_t at = 0; at < sectors; at += 2) {
		// the last odd sector with the one before it, so every read is of two
		const std::uint32_t start = sectors >= 2 && at + 2 > sectors ? sectors - 2 : at;
		const std::uint32_t reading = sectors >= 2 ? 2 : 1;
		if (!device_.read(first - 1u + start, reading, pair[0].bytes)) {
			return false;
		}
		for (std::uint32_t i = 0; i < reading; ++i) {
			const std::uint32_t offset = (start + i) * fs::SECTOR_SIZE;
			const std::uint32_t length = count - offset < fs::SECTOR_SIZE ? count - offset : fs::SECTOR_SIZE;
			if (memcmp(pair[i].bytes, buffer + offset, length) != 0) {
				return false;
			}
		}
	}
	return true;
}

QosFs::CoreReplacement QosFs::replace_core(const std::string_view name, const void *buffer, const std::uint32_t count,
	const Flush flush)
{
	const SpinLock::HoldKeepingInterrupts hold{write_lock_};
	std::uint16_t table_sector = 0;
	std::uint32_t index = 0;
	Sector work;
	if (name.find('/') != std::string_view::npos || !locate(name, table_sector, index, work)
		|| reinterpret_cast<const fs::FileTable *>(work.bytes)->files[index].attributes != fs::ATTR_CORE) {
		return CoreReplacement::NOT_A_CORE_FILE;
	}
	const std::uint32_t sectors = count / fs::SECTOR_SIZE + (count % fs::SECTOR_SIZE != 0 ? 1 : 0);
	std::uint32_t first = 0;
	if (count == 0 || !find_free_run(sectors, first)) {
		return CoreReplacement::NO_ROOM;
	}
	const auto *bytes = static_cast<const std::uint8_t *>(buffer);
	if (!write_run(first, bytes, count) || !flush()) {
		return CoreReplacement::NOT_WRITTEN;
	}
	if (!run_holds(first, bytes, count)) {
		return CoreReplacement::READS_BACK_DIFFERENTLY;
	}
	// the switch: one sector, read again (the work buffer was reused)
	if (!read_table_sector(table_sector, work)) {
		return CoreReplacement::SWITCH_FAILED;
	}
	auto &entry = reinterpret_cast<fs::FileTable *>(work.bytes)->files[index];
	entry.sector = static_cast<std::uint16_t>(first);
	entry.size = count;
	if (!device_.write(table_sector - 1u, 1, work.bytes) || !flush()) {
		return CoreReplacement::SWITCH_FAILED;
	}
	return CoreReplacement::REPLACED;
}

bool QosFs::file_entry(const std::string_view directory, const std::uint32_t index, fs::FileEntry &entry)
{
	std::uint16_t table_sector = fs::SECTOR_ROOT;
	Sector work;
	if (!directory.empty() && !find_directory(directory, table_sector, work)) {
		return false;
	}
	TableWalk walk{*this, table_sector, work};
	for (std::uint32_t before = 0; walk.next(); before += walk.table().count()) {
		if (index - before < walk.table().count()) {
			entry = walk.table().files[index - before];
			return true;
		}
	}
	return false;
}

std::uint32_t QosFs::file_count(const std::string_view directory)
{
	std::uint16_t table_sector = fs::SECTOR_ROOT;
	Sector work;
	if (!directory.empty() && !find_directory(directory, table_sector, work)) {
		return 0;
	}
	std::uint32_t count = 0;
	TableWalk walk{*this, table_sector, work};
	while (walk.next()) {
		count += walk.table().count();
	}
	return count;
}

bool QosFs::vdir_entry(const std::uint32_t index, fs::DirEntry &entry)
{
	Sector work;
	if (!read_table_sector(fs::SECTOR_VDIR, work)) {
		return false;
	}
	const auto &vdir = *reinterpret_cast<const fs::VdirTable *>(work.bytes);
	if (index >= vdir.directory_count || index >= fs::MAX_DIRECTORIES) {
		return false;
	}
	entry = vdir.directories[index];
	return true;
}

bool QosFs::is_directory(const std::string_view name)
{
	std::uint16_t table_sector = 0;
	Sector work;
	return find_directory(name, table_sector, work);
}

bool QosFs::read(const File &file, void *buffer)
{
	auto *out = static_cast<std::uint8_t *>(buffer);
	const std::uint32_t full = file.size / fs::SECTOR_SIZE;
	const std::uint32_t tail = file.size % fs::SECTOR_SIZE;

	if (full > 0 && !device_.read(file.first_block, full, out)) {
		return false;
	}
	if (tail > 0) {
		// the last block goes through a sector of its own, so nothing is written past file.size
		Sector last;
		if (!device_.read(file.first_block + full, 1, last.bytes)) {
			return false;
		}
		memcpy(out + full * fs::SECTOR_SIZE, last.bytes, tail);
	}
	return true;
}

} // namespace qos::storage
