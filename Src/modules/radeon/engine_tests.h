#pragma once
// What the copy engine can do, tried (radeon::test_engine, test_copy) and
// timed (radeon::measure)
#include "cards.h"

namespace radeon::engine_tests {

Result write_a_word(const cards::Found &card);
Result fill_and_copy(const cards::Found &card);
Result measure(const cards::Found &card, Speeds &speeds);

} // namespace radeon::engine_tests
