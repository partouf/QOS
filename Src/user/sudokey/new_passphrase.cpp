#include "new_passphrase.h"
#include "../sudo/passphrase.h"

#include "qos/runtime/print.h"
#include "qos/runtime/stream.h"

using namespace std::literals;

namespace sudokey::new_passphrase {

std::optional<std::string> ask(std::string &left_over)
{
	auto first = sudo::passphrase::ask("sudokey: new passphrase: ", left_over);
	if (!first) {
		return std::nullopt;
	}
	auto second = sudo::passphrase::ask("sudokey: the new passphrase again: ", left_over);
	const bool is_same = second && *second == *first;
	if (second) {
		sudo::passphrase::forget(*second);
	}
	if (!is_same || first->size() < SHORTEST) {
		qos::runtime::println(qos::runtime::stream::err(), "sudokey: {}", is_same ? "a passphrase of at least " + std::to_string(SHORTEST) + " characters, please"
				  : "the two weren't the same"s);
		sudo::passphrase::forget(*first);
		return std::nullopt;
	}
	return first;
}

} // namespace sudokey::new_passphrase
