// netsockets' results as errno values (see socket_errors.h)
#include "sockets/socket_errors.h"

#include <errno.h>

namespace qos::posix::socket_errors {

int of(const netsockets::SendResult result)
{
	switch (result) {
	case netsockets::SendResult::SENT:
		return 0;
	case netsockets::SendResult::NO_INTERFACE:
	case netsockets::SendResult::NO_ROUTE:
		return ENETUNREACH;
	case netsockets::SendResult::NO_NEIGHBOUR:
		return EHOSTUNREACH;
	case netsockets::SendResult::TOO_BIG:
		return EMSGSIZE;
	case netsockets::SendResult::DEVICE_REFUSED:
		return ENOBUFS;
	case netsockets::SendResult::NO_SOCKET:
		return EBADF;
	}
	return EIO;
}

int of(const netsockets::StreamError error)
{
	switch (error) {
	case netsockets::StreamError::TIMED_OUT:
		return EAGAIN;
	case netsockets::StreamError::NO_SOCKET:
		return EBADF;
	case netsockets::StreamError::RESET:
		return ECONNRESET;
	case netsockets::StreamError::REFUSED:
		return ECONNREFUSED;
	case netsockets::StreamError::GAVE_UP:
		return ETIMEDOUT;
	case netsockets::StreamError::ABORTED:
		return ECONNABORTED;
	case netsockets::StreamError::NO_INTERFACE:
	case netsockets::StreamError::NO_ROUTE:
		return ENETUNREACH;
	case netsockets::StreamError::NO_NEIGHBOUR:
		return EHOSTUNREACH;
	case netsockets::StreamError::ADDRESS_IN_USE:
		return EADDRINUSE;
	case netsockets::StreamError::NO_ROOM:
		return ENOBUFS;
	case netsockets::StreamError::BAD_ARGUMENTS:
		return EINVAL;
	}
	return EIO;
}

int of_connect(const netsockets::StreamError error)
{
	return error == netsockets::StreamError::TIMED_OUT ? ETIMEDOUT : of(error);
}

int of_listen(const netsockets::StreamError error)
{
	return error == netsockets::StreamError::NO_INTERFACE ? EADDRNOTAVAIL : of(error);
}

int of(const netsockets::ReceiveError error)
{
	return error == netsockets::ReceiveError::TIMED_OUT ? EAGAIN : EBADF;
}

} // namespace qos::posix::socket_errors
