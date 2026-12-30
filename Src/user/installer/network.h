#pragma once

namespace installer::network {

// Asks for the network's settings until bin/netdiag finds that it works:
// used at once, and in the volume in memory for the installed QOS. No disk is
// written. False at the end of the input, or if there is no card QOS can use.
bool set_up();

} // namespace installer::network
