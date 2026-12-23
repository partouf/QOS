// The records' constructors (see types.h)
#include "bindist/types.h"

#include <utility>

namespace bindist {

Error::Error(const ErrorKind kind, std::string message, const long http_status, std::string code)
	: kind{kind}, message{std::move(message)}, http_status{http_status}, code{std::move(code)}
{
}

} // namespace bindist
