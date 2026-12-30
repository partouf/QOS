#pragma once

namespace installer::asked {

// Asks everything first, says what will be there and what goes, writes only
// after "erase" was typed, and restarts the machine. The exit code.
int install();

} // namespace installer::asked
