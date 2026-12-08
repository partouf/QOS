#pragma once
// The sockets of programs that ended (ended.cpp): netsockets subscribes to
// programs::TOPIC and closes an ended program's sockets at the start of its
// next call, as channels does with its connections.

namespace netsockets::ended {

bool start();	// false if the subscription failed
void close_sockets();

} // namespace netsockets::ended
