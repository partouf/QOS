#pragma once
// Sound with the picture, over HDMI: the output switched from DVI, which is
// how the firmware uses it, and the packets that carry sound. The samples
// come from the card's HD Audio controller (the module hdaudio).
#include "cards.h"

namespace radeon::hdmi {

// Result::NO_MODE: no output with a signal this knows
Result sound_on(const cards::Found &card);
// DVI again, as the firmware had it
Result sound_off(const cards::Found &card);

} // namespace radeon::hdmi
