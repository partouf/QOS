// Virtual consoles (virtual_consoles.h)
#include "virtual_consoles.h"
#include "translation.h"

#include "qos/modules/channels.h"

#include <cerrno>

namespace linux_layer::virtual_consoles::detail {

constexpr std::uint32_t TYPE = 'V';
constexpr std::uint32_t GET_MODE = 0x5601;	// VT_GETMODE
constexpr std::uint32_t SET_MODE = 0x5602;	// VT_SETMODE
constexpr std::uint32_t GET_STATE = 0x5603;	// VT_GETSTATE
constexpr std::uint32_t RELEASE_DISPLAY = 0x5605;	// VT_RELDISP
constexpr std::uint32_t WAIT_ACTIVE = 0x5607;	// VT_WAITACTIVE

// Linux's struct vt_mode
struct Mode {
	char mode;	// VT_AUTO 0, VT_PROCESS 1
	char waits;
	std::int16_t release_signal;
	std::int16_t acquire_signal;
	std::int16_t unused;
};
static_assert(sizeof(Mode) == 8);

// Linux's struct vt_stat
struct State {
	std::uint16_t active;	// counted from 1, as tty1
	std::uint16_t signal;
	std::uint16_t open;	// a bit per console
};
static_assert(sizeof(State) == 6);

Mode mode{};

} // namespace linux_layer::virtual_consoles::detail

namespace linux_layer::virtual_consoles {

bool is_request(const std::uint32_t request)
{
	return (request >> 8 & 0xFF) == detail::TYPE;
}

std::int32_t control(const std::uint32_t request, void *const argument)
{
	switch (request) {
	case detail::GET_MODE:
		*static_cast<detail::Mode *>(argument) = detail::mode;
		return 0;
	case detail::SET_MODE:
		detail::mode = *static_cast<const detail::Mode *>(argument);
		return 0;
	case detail::GET_STATE: {
		const auto terminal = channels::terminal_of(channels::IN);
		if (terminal == channels::NOT_A_TERMINAL) {
			return -translation::linux_error(ENOTTY);
		}
		const auto number = static_cast<std::uint16_t>(static_cast<std::uint32_t>(terminal) + 1);
		*static_cast<detail::State *>(argument) = {number, 0, static_cast<std::uint16_t>(1u << number)};
		return 0;
	}
	case detail::RELEASE_DISPLAY:
	case detail::WAIT_ACTIVE:	// the picture is the terminal's: drawn into while another one is shown
		return 0;
	default:
		return -translation::linux_error(ENOTTY);
	}
}

} // namespace linux_layer::virtual_consoles
