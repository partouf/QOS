// The ring 0 module hdaudio (interface qos/modules/hdaudio.h): the
// controllers are controller.cpp's, the sound chips behind them codec.cpp's,
// the samples outputs.cpp's. This file holds the exports and init.
#include "outputs.h"

#include "qos/memory.h"
#include "qos/abi/module_api.h"
#include "qos/modules/hdaudio.h"
#include "qos/modules/programs.h"

#include <cstdint>
#include <span>

bool hdaudio::output(const std::uint32_t index, const std::span<char> out)
{
	Output output;
	if (out.size() != sizeof(output) || !outputs::describe(index, output)) {
		return false;
	}
	memcpy(out.data(), &output, sizeof(output));
	return true;
}

bool hdaudio::choose(const std::uint32_t index)
{
	return outputs::choose(index);
}

std::uint32_t hdaudio::write(const std::uint32_t index, const std::span<const char> samples)
{
	return outputs::write(index, samples);
}

std::uint32_t hdaudio::waiting(const std::uint32_t index)
{
	return outputs::waiting(index);
}

void hdaudio::set_volume(const std::uint32_t volume)
{
	outputs::set_loudness(volume, outputs::is_muted());
}

std::uint32_t hdaudio::volume()
{
	return outputs::volume();
}

void hdaudio::set_muted(const bool is_muted)
{
	outputs::set_loudness(outputs::volume(), is_muted);
}

bool hdaudio::is_muted()
{
	return outputs::is_muted();
}

namespace hdaudio::detail {

std::uint32_t init(const qos::module_api::Environment &)
{
	return outputs::init() ? 0 : 1;	// none is fine too
}

constexpr qos::module_api::Export EXPORTS[] = {
	qos::module_api::export_function<static_cast<bool (*)(std::uint32_t, std::span<char>)>(hdaudio::output)>("output"),
	qos::module_api::export_function<hdaudio::choose>("choose", qos::module_api::up_to_clearance(programs::CLEARANCE_DAEMONS)),
	qos::module_api::export_function<hdaudio::write>("write"),
	qos::module_api::export_function<hdaudio::waiting>("waiting"),
	qos::module_api::export_function<hdaudio::set_volume>("set_volume"),
	qos::module_api::export_function<hdaudio::volume>("volume"),
	qos::module_api::export_function<hdaudio::set_muted>("set_muted"),
	qos::module_api::export_function<hdaudio::is_muted>("is_muted"),
};

} // namespace hdaudio::detail

QOS_MODULE("hdaudio", hdaudio::detail::EXPORTS, hdaudio::detail::init);
