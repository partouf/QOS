// An NVMe controller (controller.h)
#include "controller.h"

#include "transfer.h"

#include "qos/memory.h"
#include "qos/text_line.h"
#include "qos/modules/debug.h"
#include "qos/modules/memory.h"
#include "qos/modules/uptime.h"

#include <algorithm>

namespace nvme::controller::detail {

constexpr std::uint32_t COMMAND_TIMEOUT_MS = 10000;
constexpr std::uint32_t IO_RING = 1;	// 0 is the admin one

} // namespace nvme::controller::detail

namespace nvme {

namespace detail = controller::detail;

std::uint32_t Controller::read_register(const std::uint32_t offset) const
{
	return *reinterpret_cast<volatile const std::uint32_t *>(registers_ + offset);
}

void Controller::write_register(const std::uint32_t offset, const std::uint32_t value)
{
	*reinterpret_cast<volatile std::uint32_t *>(registers_ + offset) = value;
}

void Controller::write_address(const std::uint32_t offset, const std::uint64_t address)
{
	write_register(offset, static_cast<std::uint32_t>(address));
	write_register(offset + 4, static_cast<std::uint32_t>(address >> 32));
}

std::uint32_t Controller::version() const
{
	return read_register(VS);
}

bool Controller::wait_ready(const bool is_ready, const std::uint32_t timeout_ms) const
{
	const auto start = uptime::milliseconds();
	for (;;) {
		const auto state = read_register(CSTS);
		if (state == 0xFFFFFFFF || (is_ready && (state & CSTS_FATAL) != 0)) {
			return false;
		}
		if (((state & CSTS_READY) != 0) == is_ready) {
			return true;
		}
		if (uptime::milliseconds() - start >= timeout_ms) {
			return false;
		}
		__builtin_ia32_pause();
	}
}

std::string_view Controller::start_rings()
{
	const auto capabilities = capabilities_of(std::uint64_t{read_register(CAP + 4)} << 32 | read_register(CAP));
	if (!capabilities.has_4kb_pages || !capabilities.has_nvm_commands) {
		return "not a kind this module drives";
	}
	constexpr std::uint32_t DOORBELLS_USED = 4;	// two rings of two pairs
	if (DOORBELLS + DOORBELLS_USED * capabilities.doorbell_distance > size_) {
		return "its doorbells aren't mapped";
	}
	write_register(CC, read_register(CC) & ~CC_ENABLE);
	if (!wait_ready(false, capabilities.timeout_ms)) {
		return "it doesn't stop";
	}
	entries_ = std::min(RingPair::MOST_ENTRIES, capabilities.most_entries);
	const auto doorbells = registers_ + DOORBELLS;
	admin_.start(registers_, doorbells, capabilities.doorbell_distance, entries_);
	io_.start(registers_, doorbells + 2 * capabilities.doorbell_distance, capabilities.doorbell_distance, entries_);
	write_register(AQA, (entries_ - 1) << 16 | (entries_ - 1));
	write_address(ASQ, admin_.submissions_physical());
	write_address(ACQ, admin_.completions_physical());
	write_register(CC, CC_ENTRY_SIZES | CC_ENABLE);
	if (!wait_ready(true, capabilities.timeout_ms)) {
		return "it doesn't get ready";
	}
	write_register(INTMS, 0xFFFFFFFF);

	constexpr std::uint32_t CONTIGUOUS = 1;
	const std::uint32_t which = (entries_ - 1) << 16 | detail::IO_RING;
	// one ring of each kind, counted from 0
	if (!admin(Admin::SET_FEATURES, 0, 0, FEATURE_NUMBER_OF_RINGS, 0)) {
		return "it refuses its number of rings";
	}
	auto command = Command{};
	command.operation = static_cast<std::uint8_t>(Admin::CREATE_COMPLETION_RING);
	command.first_page = io_.completions_physical();
	command.arguments[0] = which;
	command.arguments[1] = CONTIGUOUS;	// no interrupts
	if (admin_.run(command, detail::COMMAND_TIMEOUT_MS) != Outcome::DONE) {
		return "it refuses a completion ring";
	}
	command.operation = static_cast<std::uint8_t>(Admin::CREATE_SUBMISSION_RING);
	command.first_page = io_.submissions_physical();
	command.arguments[1] = detail::IO_RING << 16 | CONTIGUOUS;	// its completion ring
	if (admin_.run(command, detail::COMMAND_TIMEOUT_MS) != Outcome::DONE) {
		return "it refuses a submission ring";
	}
	return {};
}

std::string_view Controller::start()
{
	buffer_ = reinterpret_cast<std::uint8_t *>(memory::allocate_dma(MOST_BYTES));
	page_list_ = reinterpret_cast<std::uint64_t *>(memory::allocate_dma(transfer::PAGE));
	if (buffer_ == nullptr || page_list_ == nullptr || !admin_.allocate() || !io_.allocate()) {
		return "no memory for it";
	}
	if (const auto why = start_rings(); !why.empty()) {
		return why;
	}
	if (!ask(IDENTIFY_CONTROLLER, 0)) {
		return "it doesn't say what it is";
	}
	const auto facts = identify::controller_facts(identify::Page{buffer_, identify::BYTES});
	namespaces_ = facts.namespaces;
	if (facts.most_pages != 0) {
		most_bytes_ = std::min(MOST_BYTES / transfer::PAGE, facts.most_pages) * transfer::PAGE;
	}
	model_length_ = static_cast<std::uint32_t>(facts.model.size());
	memcpy(model_, facts.model.data(), model_length_);
	return {};
}

Command Controller::with_data(const std::uint8_t operation, const std::uint32_t name_space, const std::uint32_t bytes)
{
	Command command{};
	command.operation = operation;
	command.name_space = name_space;
	if (bytes != 0) {
		const auto places = transfer::places_of(memory::physical(reinterpret_cast<std::uintptr_t>(buffer_)), bytes,
			{page_list_, transfer::PAGE / sizeof(std::uint64_t)}, memory::physical(reinterpret_cast<std::uintptr_t>(page_list_)));
		command.first_page = places.first;
		command.second_page = places.second;
	}
	return command;
}

bool Controller::admin(const Admin operation, const std::uint32_t name_space, const std::uint32_t bytes,
	const std::uint32_t argument0, const std::uint32_t argument1)
{
	auto command = with_data(static_cast<std::uint8_t>(operation), name_space, bytes);
	command.arguments[0] = argument0;
	command.arguments[1] = argument1;
	return admin_.run(command, detail::COMMAND_TIMEOUT_MS) == Outcome::DONE;
}

bool Controller::ask(const std::uint32_t what, const std::uint32_t name_space)
{
	return admin(Admin::IDENTIFY, name_space, identify::BYTES, what);
}

std::uint32_t Controller::namespaces(const std::span<std::uint32_t> numbers)
{
	const qos::SpinLock::HoldKeepingInterrupts hold{lock_};
	std::uint32_t count = 0;
	if (version() >= VERSION_1_1 && ask(IDENTIFY_NAMESPACE_LIST, 0)) {
		for (; count < numbers.size() && count < identify::BYTES / 4; ++count) {
			std::uint32_t number;
			memcpy(&number, buffer_ + count * 4, sizeof(number));
			if (number == 0) {
				break;
			}
			numbers[count] = number;
		}
		return count;
	}
	for (; count < numbers.size() && count < namespaces_; ++count) {
		numbers[count] = count + 1;
	}
	return count;
}

bool Controller::facts(const std::uint32_t name_space, identify::NamespaceFacts &facts)
{
	const qos::SpinLock::HoldKeepingInterrupts hold{lock_};
	if (!ask(IDENTIFY_NAMESPACE, name_space)) {
		return false;
	}
	const auto found = identify::namespace_facts(identify::Page{buffer_, identify::BYTES});
	if (found) {
		facts = *found;
	}
	return found.has_value();
}

bool Controller::read(const std::uint32_t name_space, const identify::NamespaceFacts &facts, std::uint64_t sector,
	std::uint32_t count, std::uint8_t *out)
{
	const qos::SpinLock::HoldKeepingInterrupts hold{lock_};
	while (count > 0) {
		const auto piece = transfer::first_piece(sector, count, facts.block_bits, most_bytes_);
		auto command = with_data(static_cast<std::uint8_t>(Io::READ), name_space, piece.blocks << facts.block_bits);
		command.arguments[0] = static_cast<std::uint32_t>(piece.block);
		command.arguments[1] = static_cast<std::uint32_t>(piece.block >> 32);
		command.arguments[2] = piece.blocks - 1;
		auto outcome = is_dead_ ? Outcome::NO_ANSWER : io_.run(command, detail::COMMAND_TIMEOUT_MS);
		if (outcome == Outcome::NO_ANSWER && !is_dead_) {
			debug::log("nvme: no answer, the controller is started again\n");
			is_dead_ = !start_rings().empty();
			outcome = is_dead_ ? Outcome::NO_ANSWER : io_.run(command, detail::COMMAND_TIMEOUT_MS);
		}
		if (outcome != Outcome::DONE) {
			qos::TextLine line;
			line.add("nvme: reading block ").add_number(piece.block).add(outcome == Outcome::REFUSED ? ": status " : ": no answer, last status ")
				.add_hex(io_.last_status()).add("\n");
			debug::log(line.view());
			return false;
		}
		const auto bytes = piece.sectors << transfer::SECTOR_BITS;
		memcpy(out, buffer_ + piece.skipped, bytes);
		out += bytes;
		sector += piece.sectors;
		count -= piece.sectors;
	}
	return true;
}

bool Controller::health(const std::span<std::uint8_t> out)
{
	const qos::SpinLock::HoldKeepingInterrupts hold{lock_};
	const auto words = static_cast<std::uint32_t>(out.size() / 4);
	if (is_dead_ || out.size() > transfer::PAGE
		|| !admin(Admin::GET_LOG, EVERY_NAMESPACE, static_cast<std::uint32_t>(out.size()), (words - 1) << 16 | LOG_HEALTH)) {
		return false;
	}
	memcpy(out.data(), buffer_, out.size());
	return true;
}

} // namespace nvme
