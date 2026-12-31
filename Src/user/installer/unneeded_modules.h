#pragma once

// The drivers whose hardware this machine hasn't got, removed from the
// volume in memory, which is what gets installed. Each is a package of its
// own, to install when it is needed later; a network driver stays in lib/,
// for sbin/netmod (Docs/HardwareSupport.md).
namespace installer::unneeded_modules {

// Says which; false if one can't be removed
bool leave_out();

} // namespace installer::unneeded_modules
