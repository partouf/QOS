// QKernel's own exports: the event system for modules, registered as the
// module "events" (interface qos/modules/events.h, kernel side
// qos/kernel/events.h). compile.sh makes its import library Output/libevents.so
// from QKernel's objects, as link_module does for a module.
//
// Every export is MODULES_ONLY and called straight from ring 0, so the
// owner is always RING0 (trusted); caller_mailbox() is how a
// module reaches the program it is working for.
#include "qos/kernel/events.h"
#include "qos/abi/module_api.h"
#include "qos/modules/events.h"
#include "qos/kernel/program.h"
#include "qos/memory.h"
#include "qos/kernel/symbols.h"

#include <cstdint>
#include <span>
#include <string_view>

std::uint32_t events::create_topic(const std::string_view name, const std::uint32_t flags)
{
	return qos::events::create_topic(name, qos::events::RING0, flags);
}

std::uint32_t events::find_topic(const std::string_view name)
{
	return qos::events::find_topic(name);
}

std::uint32_t events::new_mailbox()
{
	return qos::events::new_mailbox();
}

std::uint32_t events::caller_mailbox()
{
	const auto *program = qos::program::current();
	return program != nullptr ? qos::events::program_mailbox(program->number) : NONE;
}

std::uint32_t events::subscribe(const std::uint32_t mailbox, const std::uint32_t topic, const std::uint32_t key)
{
	return qos::events::subscribe(mailbox, topic, key);
}

bool events::unsubscribe(const std::uint32_t mailbox, const std::uint32_t subscription)
{
	return qos::events::unsubscribe(mailbox, subscription, qos::events::RING0);
}

bool events::publish(const std::span<const char> in)
{
	Event event;
	if (in.size() != sizeof(event)) {
		return false;
	}
	memcpy(&event, in.data(), sizeof(event));
	return qos::events::publish(qos::events::RING0, event);
}

bool events::has_event(const std::uint32_t mailbox)
{
	return qos::events::waiting_count(mailbox) != 0;
}

bool events::prepare_wait(const std::uint32_t mailbox)
{
	return qos::events::prepare_wait(mailbox);
}

bool events::receive(const std::uint32_t mailbox, const std::span<char> out)
{
	Event event;
	if (out.size() != sizeof(event) || !qos::events::receive(mailbox, event)) {
		return false;
	}
	memcpy(out.data(), &event, sizeof(event));	// the caller's buffer need not be aligned
	return true;
}

namespace events::detail {

constexpr qos::module_api::Export EXPORTS[] = {
	qos::module_api::export_function<events::create_topic>("create_topic", qos::module_api::MODULES_ONLY),
	qos::module_api::export_function<events::find_topic>("find_topic", qos::module_api::MODULES_ONLY),
	qos::module_api::export_function<events::new_mailbox>("new_mailbox", qos::module_api::MODULES_ONLY),
	qos::module_api::export_function<events::caller_mailbox>("caller_mailbox", qos::module_api::MODULES_ONLY),
	qos::module_api::export_function<events::subscribe>("subscribe", qos::module_api::MODULES_ONLY),
	qos::module_api::export_function<events::unsubscribe>("unsubscribe", qos::module_api::MODULES_ONLY),
	qos::module_api::export_function<static_cast<bool (*)(std::span<const char>)>(events::publish)>("publish", qos::module_api::MODULES_ONLY),
	qos::module_api::export_function<events::has_event>("has_event", qos::module_api::MODULES_ONLY),
	qos::module_api::export_function<events::prepare_wait>("prepare_wait", qos::module_api::MODULES_ONLY),
	qos::module_api::export_function<static_cast<bool (*)(std::uint32_t, std::span<char>)>(events::receive)>("receive", qos::module_api::MODULES_ONLY),
};

constexpr qos::module_api::ModuleInfo INFO{
	qos::module_api::MAGIC, qos::module_api::VERSION, qos::module_api::module_name("events"),
	EXPORTS, sizeof(EXPORTS) / sizeof(EXPORTS[0]), nullptr};

} // namespace events::detail

namespace qos::events {

QOS_CALL bool register_exports()
{
	return qos::symbols::register_module(::events::detail::INFO);
}

} // namespace qos::events
