// The copper PHY and the MAC's mode (link.h)
#include "link.h"

#include "registers.h"

namespace bce::link::detail {

constexpr std::uint16_t ADVERTISED = registers::PHY_ABILITY_SELECTOR_802_3 | registers::PHY_ABILITY_10_HALF
	| registers::PHY_ABILITY_10_FULL | registers::PHY_ABILITY_100_HALF | registers::PHY_ABILITY_100_FULL;
constexpr std::uint16_t GIGABIT_ADVERTISED = registers::PHY_GIGABIT_ADVERTISE_HALF | registers::PHY_GIGABIT_ADVERTISE_FULL;

// The best both sides offered, from the gigabit registers first (the
// partner's bits there sit two higher than ours), then the 10/100 ones
State resolve(const std::uint16_t gigabit_ours, const std::uint16_t gigabit_partner, const std::uint16_t ours,
	const std::uint16_t partner)
{
	const std::uint16_t gigabit_common = gigabit_ours & (gigabit_partner >> 2);
	if ((gigabit_common & registers::PHY_GIGABIT_ADVERTISE_FULL) != 0) {
		return {true, 1000, true};
	}
	if ((gigabit_common & registers::PHY_GIGABIT_ADVERTISE_HALF) != 0) {
		return {true, 1000, false};
	}
	const std::uint16_t common = ours & partner;
	if ((common & registers::PHY_ABILITY_100_FULL) != 0) {
		return {true, 100, true};
	}
	if ((common & registers::PHY_ABILITY_100_HALF) != 0) {
		return {true, 100, false};
	}
	if ((common & registers::PHY_ABILITY_10_FULL) != 0) {
		return {true, 10, true};
	}
	return {true, 10, false};
}

} // namespace bce::link::detail

namespace bce::link {

std::optional<std::uint32_t> identify(chip::Chip &chip)
{
	const auto high = chip.read_phy(registers::PHY_IDENTIFIER_1);
	const auto low = chip.read_phy(registers::PHY_IDENTIFIER_2);
	if (!high || !low) {
		return std::nullopt;
	}
	return std::uint32_t{*high} << 16 | *low;
}

bool negotiate(chip::Chip &chip)
{
	return chip.write_phy(registers::PHY_ADVERTISED, detail::ADVERTISED)
		&& chip.write_phy(registers::PHY_GIGABIT_CONTROL, detail::GIGABIT_ADVERTISED)
		&& chip.write_phy(registers::PHY_CONTROL, registers::PHY_CONTROL_NEGOTIATION | registers::PHY_CONTROL_RESTART_NEGOTIATION);
}

std::optional<State> read(chip::Chip &chip)
{
	// the link bit stays low once it fell until read: the second read is now
	const auto latched = chip.try_read_phy(registers::PHY_STATUS);
	const auto status = chip.try_read_phy(registers::PHY_STATUS);
	if (!latched || !status) {
		return std::nullopt;
	}
	if ((*status & registers::PHY_STATUS_LINK) == 0) {
		return State{false, 0, false};
	}
	const auto gigabit_ours = chip.try_read_phy(registers::PHY_GIGABIT_CONTROL);
	const auto gigabit_partner = chip.try_read_phy(registers::PHY_GIGABIT_STATUS);
	const auto ours = chip.try_read_phy(registers::PHY_ADVERTISED);
	const auto partner = chip.try_read_phy(registers::PHY_PARTNER);
	if (!gigabit_ours || !gigabit_partner || !ours || !partner) {
		return std::nullopt;
	}
	return detail::resolve(*gigabit_ours, *gigabit_partner, *ours, *partner);
}

void apply(const chip::Chip &chip, const State &state)
{
	auto mode = chip.read(registers::MAC_MODE) & ~(registers::MAC_MODE_PORT_MASK | registers::MAC_MODE_HALF_DUPLEX
		| registers::MAC_MODE_LOOPBACK | registers::MAC_MODE_FORCE_LINK | registers::MAC_MODE_2500);
	switch (state.megabits) {
	case 10: mode |= registers::MAC_MODE_PORT_MII_10; break;
	case 100: mode |= registers::MAC_MODE_PORT_MII; break;
	default: mode |= registers::MAC_MODE_PORT_GMII; break;
	}
	if (!state.is_full_duplex) {
		mode |= registers::MAC_MODE_HALF_DUPLEX;
	}
	chip.write(registers::MAC_MODE, mode);
	chip.clear_bits(registers::MAC_RECEIVE_MODE, registers::MAC_RECEIVE_MODE_FLOW_CONTROL);
	chip.clear_bits(registers::MAC_SEND_MODE, registers::MAC_SEND_MODE_FLOW_CONTROL);
}

} // namespace bce::link
