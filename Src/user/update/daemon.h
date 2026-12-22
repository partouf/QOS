// sbin/update's daemon (daemon.cpp): listens on the local socket "update"
// for anyone, installs what each caller sends if its signature is valid
// (installing.h), answers one line and closes
#pragma once

namespace update::daemon {

// Serve until the listener can't be had (exit code 2), else forever
int serve();

} // namespace update::daemon
