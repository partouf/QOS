// Events through system calls (qos/runtime/events.h)
#include "qos/runtime/events.h"
#include "qos/runtime/system_call.h"

#include <cstdint>
#include <string_view>

namespace qos::runtime {

Topic::Topic(Topic &&other) noexcept : id_{other.id_}, subscription_{other.subscription_}
{
	other.subscription_ = events::NONE;
}

Topic &Topic::operator=(Topic &&other) noexcept
{
	if (this != &other) {
		unsubscribe();
		id_ = other.id_;
		subscription_ = other.subscription_;
		other.subscription_ = events::NONE;
	}
	return *this;
}

Topic::~Topic()
{
	unsubscribe();
}

Topic Topic::create(const std::string_view name, const std::uint32_t flags)
{
	return Topic{static_cast<std::uint32_t>(
		system_call(syscall::EVENT_CREATE, reinterpret_cast<std::uintptr_t>(name.data()), name.size(), flags))};
}

Topic Topic::find(const std::string_view name)
{
	return Topic{static_cast<std::uint32_t>(system_call(syscall::EVENT_FIND, reinterpret_cast<std::uintptr_t>(name.data()), name.size()))};
}

bool Topic::subscribe(const std::uint32_t key)
{
	unsubscribe();
	subscription_ = system_call(syscall::EVENT_SUBSCRIBE, id_, key);
	return is_subscribed();
}

bool Topic::unsubscribe()
{
	if (!is_subscribed()) {
		return false;
	}
	const bool done = system_call(syscall::EVENT_UNSUBSCRIBE, subscription_) == 0;
	subscription_ = events::NONE;
	return done;
}

bool Topic::publish(const std::uint32_t kind, const std::uint32_t key, const std::uint64_t data0,
	const std::uint64_t data1) const
{
	const events::Event event{id_, kind, key, 0, {data0, data1}};
	return system_call(syscall::EVENT_PUBLISH, reinterpret_cast<std::uintptr_t>(&event)) == 0;
}

bool Mailbox::receive(events::Event &event)
{
	return system_call(syscall::EVENT_RECEIVE, reinterpret_cast<std::uintptr_t>(&event)) == 0;
}

bool Mailbox::wait(const std::uint32_t timeout)
{
	return system_call(syscall::EVENT_WAIT, timeout) == 0;
}

} // namespace qos::runtime
