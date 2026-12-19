#pragma once

// Where windows go: none overlaps (Docs/Compositor.md). For now side by
// side, each as high as the screen, the width shared equally, the leftover
// pixels to the last; the rule is open (Compositor.md, question 1).

#include "seams.h"

#include <cstddef>
#include <vector>

namespace wayland::server::placement {

std::vector<Rect> side_by_side(Size screen, std::size_t count);

} // namespace wayland::server::placement
