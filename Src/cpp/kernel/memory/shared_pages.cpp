// Memory shared between programs (see qos/kernel/shared_pages.h)
#include "qos/kernel/shared_pages.h"
#include "qos/kernel/frames.h"
#include "qos/kernel/heap.h"
#include "qos/kernel/paging.h"
#include "qos/kernel/program.h"
#include "qos/kernel/randomness.h"
#include "qos/memory.h"
#include "qos/spinlock.h"

#include <algorithm>
#include <cstdint>
#include <new>
#include <span>

namespace qos::shared_pages::detail {

struct Block {
	frames::Frame *frames;	// pages of them (heap), changed only on the boot processor
	std::uint32_t pages;
	std::uint32_t mappings;	// how many mappings there are (and maps under way)
	std::uint32_t creator;	// the program that made it; of a held block, the one charged for it
	bool was_mapped;	// once mapped, it goes with its last mapping
	bool is_held;	// a module's (make_held): only free_held ends it
	std::uint32_t room;	// frames there is room for
};

struct Token {
	std::uint32_t number;
	Block *block;
	syscall::Protection right;
	bool is_derived;
	std::uint32_t claimed_by;	// the program that mapped it first, 0: nobody yet
};

struct Mapping {
	std::uint32_t program;
	std::uintptr_t address;
	std::uint32_t pages;
	Block *block;
	syscall::Protection right;
};

// A growing array on the kernel heap (under the lock): items move when it
// grows or one is taken out, so they are found again by what they hold
template<typename Item>
struct Table {
	Item *items;
	std::uint32_t count;
	std::uint32_t room;

	std::span<Item> all() { return std::span<Item>{items, count}; }

	bool add(const Item &item)
	{
		if (count == room) {
			const auto bigger = room == 0 ? 16 : room * 2;
			auto *const moved = static_cast<Item *>(heap::allocate(bigger * static_cast<std::uint32_t>(sizeof(Item))));
			if (moved == nullptr) {
				return false;
			}
			if (count != 0) {
				memcpy(moved, items, count * sizeof(Item));
			}
			heap::free(items);
			items = moved;
			room = bigger;
		}
		items[count++] = item;
		return true;
	}

	void remove(const std::uint32_t index)
	{
		items[index] = items[--count];
	}
};

constinit SpinLock lock;
constinit Table<Token> tokens{};
constinit Table<Mapping> mappings{};

constexpr std::uint32_t NOT_FOUND = 0xFFFFFFFF;

// The index of token's record (lock held), NOT_FOUND if none
std::uint32_t find_token(const std::uint32_t number)
{
	for (std::uint32_t i = 0; i < tokens.count; ++i) {
		if (tokens.items[i].number == number) {
			return i;
		}
	}
	return NOT_FOUND;
}

// The index of program's mapping that starts at address (lock held)
std::uint32_t find_mapping(const std::uint32_t program, const std::uintptr_t address)
{
	for (std::uint32_t i = 0; i < mappings.count; ++i) {
		if (mappings.items[i].program == program && mappings.items[i].address == address) {
			return i;
		}
	}
	return NOT_FOUND;
}

// The index of program's mapping that holds page (lock held)
std::uint32_t mapping_holding(const std::uint32_t program, const std::uintptr_t page)
{
	for (std::uint32_t i = 0; i < mappings.count; ++i) {
		const auto &mapping = mappings.items[i];
		if (mapping.program == program && page >= mapping.address
			&& page - mapping.address < std::uint64_t{mapping.pages} * paging::PAGE_SIZE) {
			return i;
		}
	}
	return NOT_FOUND;
}

// Blocks that died under the lock, freed after it
struct Dead {
	Block *blocks[8];
	std::uint32_t count;
	bool is_full() const { return count == sizeof(blocks) / sizeof(blocks[0]); }
};

// Take block out (lock held): its tokens are forgotten
void forget(Block *const block)
{
	for (std::uint32_t i = 0; i < tokens.count;) {
		if (tokens.items[i].block == block) {
			tokens.remove(i);
		} else {
			++i;
		}
	}
}

void free_block(Block *const block)
{
	for (const auto frame : std::span{block->frames, block->pages}) {
		frames::free(frame);
	}
	heap::free(block->frames);
	heap::free(block);
}

// One mapping fewer of block (lock held); whether it died (forgotten, for
// the caller to free after the lock)
bool drop_mapping(Block *const block)
{
	--block->mappings;
	if (block->mappings != 0 || !block->was_mapped) {
		return false;
	}
	forget(block);
	return true;
}

std::uint32_t random_token()
{
	for (;;) {
		std::uint32_t value;
		if (!randomness::fill(std::span<char>{reinterpret_cast<char *>(&value), sizeof(value)})) {
			return NO_TOKEN;
		}
		value &= MAX_TOKEN;
		if (value >= MIN_TOKEN) {
			return value;
		}
	}
}

std::uint32_t page_flags(const syscall::Protection right)
{
	return paging::USER | paging::SHARED | paging::BY_PROGRAM | paging::NO_EXECUTE
		| (right == syscall::Protection::WRITABLE ? paging::WRITABLE : 0);
}

// Undo the pages map() mapped from first up to (not including) end: those
// it mapped from the block are unmapped, the new frames freed too
void undo_pages(const std::uintptr_t first, const std::uintptr_t end, const std::uintptr_t new_from)
{
	for (auto page = first; page < end; page += paging::PAGE_SIZE) {
		const auto frame = paging::frame_at(page);
		paging::unmap(page);
		if (page >= new_from) {
			frames::free(frame);
		}
	}
}

// A new block, its token in the table: the token, NO_TOKEN if memory runs
// out or the generator was never seeded
std::uint32_t make_block(const std::uint32_t creator, const bool is_held)
{
	auto *const memory = heap::allocate(sizeof(Block));
	if (memory == nullptr) {
		return NO_TOKEN;
	}
	auto *const block = new (memory) Block{nullptr, 0, 0, creator, false, is_held, 0};
	for (;;) {
		const auto number = random_token();
		if (number == NO_TOKEN) {
			break;
		}
		const SpinLock::Hold hold{lock};
		if (find_token(number) != NOT_FOUND) {
			continue;
		}
		if (!tokens.add(Token{number, block, syscall::Protection::WRITABLE, false, 0})) {
			break;
		}
		return number;
	}
	heap::free(block);
	return NO_TOKEN;
}

// The held block of token (lock held), nullptr if it isn't one's
Block *held_block(const std::uint32_t token)
{
	const auto index = find_token(token);
	return index != NOT_FOUND && tokens.items[index].block->is_held ? tokens.items[index].block : nullptr;
}

// Pages of the held blocks charged to owner (lock held; a held block has
// one token, its own)
std::uint32_t pages_held_by(const std::uint32_t owner)
{
	std::uint32_t pages = 0;
	for (const auto &token : tokens.all()) {
		pages += token.block->is_held && token.block->creator == owner ? token.block->pages : 0;
	}
	return pages;
}

// Pages that hold bytes bytes
std::uint64_t pages_for(const std::uint64_t bytes)
{
	return (bytes + paging::PAGE_SIZE - 1) / paging::PAGE_SIZE;
}

// frame mapped at SCRATCH_PAGE (the boot processor's), writable: its bytes;
// nullptr if it can't be. close_window() after.
char *window_on(const frames::Frame frame)
{
	return paging::map(paging::SCRATCH_PAGE, frame, paging::WRITABLE | paging::NO_EXECUTE)
		? reinterpret_cast<char *>(paging::SCRATCH_PAGE) : nullptr;
}

void close_window()
{
	paging::unmap(paging::SCRATCH_PAGE);
}

// Zero frame's bytes from offset on
bool zero_from(const frames::Frame frame, const std::uint32_t offset)
{
	auto *const bytes = window_on(frame);
	if (bytes == nullptr) {
		return false;
	}
	memset(bytes + offset, 0, paging::PAGE_SIZE - offset);
	close_window();
	return true;
}

// The held block grown to pages (more than it has), zeroed; as far as
// frames and the heap allow (its frames change only on the boot processor)
void grow_held(Block &block, const std::uint32_t pages)
{
	if (pages > block.room) {
		const auto room = std::max({pages, block.room * 2, std::uint32_t{16}});
		auto *const moved = static_cast<frames::Frame *>(heap::allocate(room * static_cast<std::uint32_t>(sizeof(frames::Frame))));
		if (moved == nullptr) {
			return;
		}
		if (block.pages != 0) {
			memcpy(moved, block.frames, block.pages * sizeof(frames::Frame));
		}
		heap::free(block.frames);
		block.frames = moved;
		block.room = room;
	}
	auto grown = block.pages;
	for (; grown < pages; ++grown) {
		const auto frame = frames::allocate();
		if (frame == frames::Frame::NONE) {
			break;
		}
		if (!zero_from(frame, 0)) {
			frames::free(frame);
			break;
		}
		block.frames[grown] = frame;
	}
	const SpinLock::Hold hold{lock};	// held_pages() reads it on any processor
	block.pages = grown;
}

} // namespace qos::shared_pages::detail

using namespace qos::shared_pages::detail;

namespace qos::shared_pages {

QOS_CALL std::uint32_t make_token(const std::uint32_t program)
{
	return make_block(program, false);
}

QOS_CALL std::uint32_t derive_token(const std::uint32_t program, const std::uint32_t token,
	const syscall::Protection right)
{
	if (right != syscall::Protection::READ_ONLY && right != syscall::Protection::WRITABLE) {
		return NO_TOKEN;
	}
	for (;;) {
		const auto number = random_token();
		if (number == NO_TOKEN) {
			return NO_TOKEN;
		}
		const SpinLock::Hold hold{lock};
		const auto index = find_token(token);
		if (index == NOT_FOUND) {
			return NO_TOKEN;
		}
		const auto original = tokens.items[index];
		const auto holder = original.claimed_by != 0 ? original.claimed_by : original.block->creator;
		if (original.is_derived || holder != program || original.block->is_held) {
			return NO_TOKEN;
		}
		if (find_token(number) != NOT_FOUND) {
			continue;
		}
		return tokens.add(Token{number, original.block, right, true, 0}) ? number : NO_TOKEN;
	}
}

QOS_CALL Mapped map(const std::uint32_t program, const std::uintptr_t address, const std::uint32_t count,
	const std::uint32_t token)
{
	Block *block;
	syscall::Protection right;
	std::uint32_t from;	// pages of the caller's mapping there already (extending it), else 0
	bool claims;
	{
		const SpinLock::Hold hold{lock};
		const auto index = find_token(token);
		if (index == NOT_FOUND) {
			return Mapped::REFUSED;
		}
		auto &record = tokens.items[index];
		if (record.claimed_by != 0 && record.claimed_by != program) {
			return Mapped::CLAIMED;
		}
		block = record.block;
		if (block->is_held) {
			return Mapped::REFUSED;
		}
		right = record.right;
		const auto existing = find_mapping(program, address);
		if (existing != NOT_FOUND && mappings.items[existing].block != block) {
			return Mapped::REFUSED;
		}
		from = existing != NOT_FOUND ? mappings.items[existing].pages : 0;
		const bool is_whole = block->pages == 0 || count == block->pages;
		if (count <= from || (existing == NOT_FOUND && !is_whole)
			|| (count > block->pages && right != syscall::Protection::WRITABLE)
			|| (existing != NOT_FOUND && right != mappings.items[existing].right)) {
			return Mapped::REFUSED;
		}
		claims = record.claimed_by == 0;
		record.claimed_by = program;
		if (existing == NOT_FOUND) {
			++block->mappings;	// keeps it alive until this map is done
		}
	}
	// the pages, outside the lock (the block's frames change only here, on
	// the boot processor)
	const auto first = address + std::uintptr_t{from} * paging::PAGE_SIZE;
	const auto end = address + std::uintptr_t{count} * paging::PAGE_SIZE;
	const auto new_pages = count > block->pages ? count - block->pages : 0;
	const auto new_from = address + std::uintptr_t{count - new_pages} * paging::PAGE_SIZE;
	frames::Frame *grown = nullptr;
	bool is_room = new_pages <= frames::free_count();
	for (auto page = first; is_room && page < end; page += paging::PAGE_SIZE) {
		is_room = !paging::is_mapped(page);
	}
	if (is_room && new_pages != 0) {
		grown = static_cast<frames::Frame *>(heap::allocate(count * static_cast<std::uint32_t>(sizeof(frames::Frame))));
		is_room = grown != nullptr;
	}
	auto done = first;
	for (; is_room && done < end; done += paging::PAGE_SIZE) {
		const auto index = (done - address) / paging::PAGE_SIZE;
		const auto is_new = done >= new_from;
		const auto frame = is_new ? frames::allocate() : block->frames[index];
		if (frame == frames::Frame::NONE || !paging::map(done, frame, page_flags(right))) {
			if (is_new && frame != frames::Frame::NONE) {
				frames::free(frame);
			}
			is_room = false;
			break;
		}
		if (is_new) {	// only with a writable token: the page is writable
			memset(reinterpret_cast<void *>(done), 0, paging::PAGE_SIZE);
			grown[index] = frame;
		}
	}
	bool is_dead = false;
	{
		const SpinLock::Hold hold{lock};
		const auto existing = find_mapping(program, address);
		if (is_room && existing == NOT_FOUND) {
			is_room = mappings.add(Mapping{program, address, count, block, right});
		}
		if (!is_room) {
			if (claims) {
				tokens.items[find_token(token)].claimed_by = 0;
			}
			if (existing == NOT_FOUND) {
				is_dead = drop_mapping(block);
			}
		} else {
			if (existing != NOT_FOUND) {
				mappings.items[existing].pages = count;
			}
			if (grown != nullptr) {
				if (block->pages != 0) {
					memcpy(grown, block->frames, block->pages * sizeof(frames::Frame));
				}
				auto *const old = block->frames;
				block->frames = grown;
				block->pages = count;
				block->room = count;
				grown = old;	// freed below
			}
			block->was_mapped = true;
		}
	}
	if (!is_room) {
		undo_pages(first, done, new_from);
	}
	heap::free(grown);
	if (is_dead) {
		free_block(block);
	}
	return is_room ? Mapped::MAPPED : Mapped::REFUSED;
}

QOS_CALL bool has_shared(const std::uintptr_t address, const std::uint32_t count)
{
	for (std::uint32_t i = 0; i < count; ++i) {
		if (paging::has_flags(address + std::uintptr_t{i} * paging::PAGE_SIZE, paging::USER | paging::SHARED | paging::BY_PROGRAM)) {
			return true;
		}
	}
	return false;
}

QOS_CALL bool unmap(const std::uint32_t program, const std::uintptr_t address, const std::uint32_t count)
{
	{
		const SpinLock::Hold hold{lock};
		const auto index = find_mapping(program, address);
		if (index == NOT_FOUND || mappings.items[index].pages != count) {
			return false;
		}
	}
	// its pages first: the frames may be freed as soon as the count drops
	for (std::uint32_t i = 0; i < count; ++i) {
		paging::unmap(address + std::uintptr_t{i} * paging::PAGE_SIZE);
	}
	Block *block;
	bool is_dead;
	{
		const SpinLock::Hold hold{lock};
		const auto index = find_mapping(program, address);	// still there: only the program changes its own
		block = mappings.items[index].block;
		mappings.remove(index);
		is_dead = drop_mapping(block);
	}
	if (is_dead) {
		free_block(block);
	}
	return true;
}

QOS_CALL bool may_protect(const std::uint32_t program, const std::uintptr_t address, const std::uint32_t count,
	const syscall::Protection protection)
{
	const SpinLock::Hold hold{lock};
	for (std::uint32_t i = 0; i < count; ++i) {
		const auto index = mapping_holding(program, address + std::uintptr_t{i} * paging::PAGE_SIZE);
		if (index != NOT_FOUND
			&& (protection == syscall::Protection::EXECUTABLE
				|| (protection == syscall::Protection::WRITABLE
					&& mappings.items[index].right != syscall::Protection::WRITABLE))) {
			return false;
		}
	}
	return true;
}

QOS_CALL bool copy(const std::uint32_t original, const std::uint32_t copy)
{
	const SpinLock::Hold hold{lock};
	const auto before = mappings.count;
	for (std::uint32_t i = 0; i < before; ++i) {
		auto mapping = mappings.items[i];
		if (mapping.program != original) {
			continue;
		}
		mapping.program = copy;
		if (!mappings.add(mapping)) {
			while (mappings.count > before) {	// the copy's again: none of them counted yet
				mappings.remove(mappings.count - 1);
			}
			return false;
		}
	}
	for (std::uint32_t i = before; i < mappings.count; ++i) {
		++mappings.items[i].block->mappings;
	}
	return true;
}

QOS_CALL void release(const std::uint32_t program)
{
	for (;;) {
		Dead dead{};
		{
			const SpinLock::Hold hold{lock};
			for (std::uint32_t i = 0; i < mappings.count && !dead.is_full();) {
				if (mappings.items[i].program != program) {
					++i;
					continue;
				}
				auto *const block = mappings.items[i].block;
				mappings.remove(i);
				if (drop_mapping(block)) {
					dead.blocks[dead.count++] = block;
				}
			}
			for (std::uint32_t i = 0; i < tokens.count && !dead.is_full();) {
				auto *const block = tokens.items[i].block;
				if (block->creator == program && !block->is_held && !block->was_mapped && block->mappings == 0) {
					forget(block);	// takes its tokens out: look at i again
					dead.blocks[dead.count++] = block;
				} else {
					++i;
				}
			}
		}
		for (auto *const block : std::span{dead.blocks, dead.count}) {
			free_block(block);
		}
		if (!dead.is_full()) {
			return;
		}
	}
}

QOS_CALL std::uint32_t make_held(const std::uint32_t owner)
{
	return make_block(owner, true);
}

QOS_CALL std::uint32_t write_held(const std::uint32_t token, const std::uint32_t offset, const std::span<const char> data)
{
	Block *block;
	std::uint32_t owner_pages;
	{
		const SpinLock::Hold hold{lock};
		block = held_block(token);
		if (block == nullptr) {
			return 0;
		}
		owner_pages = pages_held_by(block->creator);
	}
	// a file's size is 32 bits
	const auto size = std::min<std::uint64_t>(data.size(), std::uint64_t{0xFFFFFFFF} - offset);
	const auto wanted = pages_for(std::uint64_t{offset} + size);
	if (wanted > block->pages) {
		auto allowed = std::min<std::uint64_t>(wanted - block->pages, frames::free_count());
		if (const auto *const caller = program::current(); caller != nullptr) {
			const auto room = program::data_room(*caller) / paging::PAGE_SIZE;
			allowed = std::min<std::uint64_t>(allowed, room > owner_pages ? room - owner_pages : 0);
		}
		if (allowed != 0) {
			grow_held(*block, block->pages + static_cast<std::uint32_t>(allowed));
		}
	}
	const std::uint64_t stored = std::uint64_t{block->pages} * paging::PAGE_SIZE;
	if (offset >= stored) {
		return 0;
	}
	const auto count = static_cast<std::uint32_t>(std::min<std::uint64_t>(size, stored - offset));
	for (std::uint32_t done = 0; done < count;) {
		const auto at = offset + done;
		const auto within = at % paging::PAGE_SIZE;
		const auto part = std::min(count - done, paging::PAGE_SIZE - within);
		auto *const bytes = window_on(block->frames[at / paging::PAGE_SIZE]);
		if (bytes == nullptr) {
			return done;
		}
		memcpy(bytes + within, data.data() + done, part);
		close_window();
		done += part;
	}
	return count;
}

QOS_CALL std::uint32_t read_held(const std::uint32_t token, const std::uint32_t offset, const std::span<char> buffer)
{
	Block *block;
	{
		const SpinLock::Hold hold{lock};
		block = held_block(token);
		if (block == nullptr) {
			return 0;
		}
	}
	const std::uint64_t stored = std::uint64_t{block->pages} * paging::PAGE_SIZE;
	if (offset >= stored) {
		return 0;
	}
	const auto count = static_cast<std::uint32_t>(std::min<std::uint64_t>(buffer.size(), stored - offset));
	for (std::uint32_t done = 0; done < count;) {
		const auto at = offset + done;
		const auto within = at % paging::PAGE_SIZE;
		const auto part = std::min(count - done, paging::PAGE_SIZE - within);
		auto *const bytes = window_on(block->frames[at / paging::PAGE_SIZE]);
		if (bytes == nullptr) {
			return done;
		}
		memcpy(buffer.data() + done, bytes + within, part);
		close_window();
		done += part;
	}
	return count;
}

QOS_CALL bool shrink_held(const std::uint32_t token, const std::uint32_t size)
{
	Block *block;
	{
		const SpinLock::Hold hold{lock};
		block = held_block(token);
		if (block == nullptr) {
			return false;
		}
	}
	const auto kept = static_cast<std::uint32_t>(pages_for(size));
	if (kept >= block->pages) {
		return size % paging::PAGE_SIZE == 0 || size / paging::PAGE_SIZE >= block->pages
			|| zero_from(block->frames[size / paging::PAGE_SIZE], size % paging::PAGE_SIZE);
	}
	const auto pages = block->pages;
	{
		const SpinLock::Hold hold{lock};
		block->pages = kept;
	}
	for (const auto frame : std::span{block->frames + kept, pages - kept}) {
		frames::free(frame);
	}
	if (kept == 0) {
		heap::free(block->frames);
		block->frames = nullptr;
		block->room = 0;
		return true;
	}
	return size % paging::PAGE_SIZE == 0 || zero_from(block->frames[kept - 1], size % paging::PAGE_SIZE);
}

QOS_CALL void free_held(const std::uint32_t token)
{
	Block *block;
	{
		const SpinLock::Hold hold{lock};
		block = held_block(token);
		if (block == nullptr) {
			return;
		}
		forget(block);
	}
	free_block(block);
}

QOS_CALL std::uint32_t held_pages(const std::uint32_t owner)
{
	const SpinLock::Hold hold{lock};
	return pages_held_by(owner);
}

} // namespace qos::shared_pages
