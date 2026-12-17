#include "starting.h"

#include <pthread.h>

namespace sshd::starting::detail {

constinit pthread_mutex_t mutex = PTHREAD_MUTEX_INITIALIZER;

} // namespace sshd::starting::detail

namespace sshd::starting {

Hold::Hold() { pthread_mutex_lock(&detail::mutex); }
Hold::~Hold() { pthread_mutex_unlock(&detail::mutex); }

} // namespace sshd::starting
