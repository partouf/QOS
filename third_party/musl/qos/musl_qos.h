/* Included before every musl file (-include): musl's internal helpers as
 * libposix and picolibc have them. libposix is linked into every program
 * and libpthread only into some, so thread cancellation (which QOS doesn't
 * have) is nothing here. */
#ifndef MUSL_QOS_H
#define MUSL_QOS_H

#include <stdio.h>
#include <unistd.h>
#include <arpa/inet.h>

#define hidden __attribute__((__visibility__("hidden")))
/* the public names (res_mkquery, dn_expand) aren't offered */
#define weak_alias(old, new)

/* the C library's own stdio calls: a file opened for reading */
#define __fopen_rb_ca(path, file, buffer, size) fopen((path), "r")
#define __fclose_ca(file) fclose(file)

#define __syscall(number, fd) close(fd)
#define __inet_aton(text, address) inet_aton((text), (address))

/* TCP Fast Open isn't QOS's: setsockopt refuses the option (ENOPROTOOPT),
 * so the TCP fallback connects as usual */
#ifndef TCP_FASTOPEN_CONNECT
#define TCP_FASTOPEN_CONNECT 30
#endif
#ifndef MSG_FASTOPEN
#define MSG_FASTOPEN 0x20000000
#endif

/* (a C library that has them, the host's for tools/tests/run.sh dns,
 * declares them in <pthread.h>: first, then replaced) */
#include <pthread.h>
#undef pthread_cleanup_push
#undef pthread_cleanup_pop
#define pthread_setcancelstate(state, old) ((void)0)
#define pthread_cleanup_push(routine, argument) { \
	void (*musl_qos_cleanup)(void *) = (routine); void *musl_qos_cleanup_argument = (argument);
#define pthread_cleanup_pop(execute) if (execute) musl_qos_cleanup(musl_qos_cleanup_argument); }

#endif
