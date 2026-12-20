/* epoll, eventfd and close_range for bin/linux (on libposix's,
   Src/user/compat/posix/events): a counter's reads and writes, epoll
   reporting it with its data, EPOLLET and EPOLLONESHOT, a pipe, a wait
   woken by another thread, and close_range. Built for the build machine
   and put on the test disk (tools/make_test_disk.sh); exits with 42 if all
   is well, on Linux too. */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <sys/epoll.h>
#include <sys/eventfd.h>
#include <time.h>
#include <unistd.h>

#ifndef CLOSE_RANGE_CLOEXEC
#define CLOSE_RANGE_CLOEXEC 4
#endif

static int failed;

static void check(const char *what, int ok)
{
	printf("%s %s\n", ok ? "pass" : "FAIL", what);
	failed += !ok;
}

static int counter;

static void *wake_later(void *argument)
{
	(void)argument;
	const struct timespec delay = {0, 50 * 1000 * 1000};
	nanosleep(&delay, NULL);
	uint64_t one = 1;
	write(counter, &one, sizeof(one));
	return NULL;
}

static int wait_for(int epoll, struct epoll_event *event, int milliseconds)
{
	return epoll_wait(epoll, event, 1, milliseconds);
}

int main(void)
{
	const int epoll = epoll_create1(EPOLL_CLOEXEC);
	check("epoll_create1", epoll >= 0);
	counter = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
	check("eventfd", counter >= 0);
	uint64_t value = 0;
	check("an empty counter: EAGAIN", read(counter, &value, sizeof(value)) < 0 && errno == EAGAIN);

	struct epoll_event event = {.events = EPOLLIN, .data = {.u64 = 0x123456789ABCull}};
	check("watched", epoll_ctl(epoll, EPOLL_CTL_ADD, counter, &event) == 0);
	check("not twice: EEXIST", epoll_ctl(epoll, EPOLL_CTL_ADD, counter, &event) < 0 && errno == EEXIST);
	struct epoll_event got = {0};
	check("nothing yet", wait_for(epoll, &got, 0) == 0);
	value = 3;
	check("written", write(counter, &value, sizeof(value)) == sizeof(value));
	check("reported, with its data", wait_for(epoll, &got, 100) == 1 && (got.events & EPOLLIN) != 0
		&& got.data.u64 == 0x123456789ABCull);
	check("read: 3", read(counter, &value, sizeof(value)) == sizeof(value) && value == 3);
	check("then nothing", wait_for(epoll, &got, 0) == 0);

	event.events = EPOLLIN | EPOLLET;
	check("EPOLLET", epoll_ctl(epoll, EPOLL_CTL_MOD, counter, &event) == 0);
	value = 1;
	write(counter, &value, sizeof(value));
	check("an edge reported", wait_for(epoll, &got, 100) == 1);
	check("not again while still ready", wait_for(epoll, &got, 0) == 0);
	read(counter, &value, sizeof(value));
	value = 1;
	write(counter, &value, sizeof(value));
	check("a new edge after it was read", wait_for(epoll, &got, 100) == 1);

	event.events = EPOLLIN | EPOLLONESHOT;
	check("EPOLLONESHOT", epoll_ctl(epoll, EPOLL_CTL_MOD, counter, &event) == 0);
	check("reported once", wait_for(epoll, &got, 100) == 1);
	check("then off", wait_for(epoll, &got, 0) == 0);
	epoll_ctl(epoll, EPOLL_CTL_MOD, counter, &event);
	check("on again after EPOLL_CTL_MOD", wait_for(epoll, &got, 100) == 1);
	read(counter, &value, sizeof(value));

	int ends[2];
	check("a pipe", pipe(ends) == 0);
	struct epoll_event pipe_event = {.events = EPOLLIN, .data = {.fd = ends[0]}};
	check("its end watched", epoll_ctl(epoll, EPOLL_CTL_ADD, ends[0], &pipe_event) == 0);
	write(ends[1], "x", 1);
	check("the pipe reported", wait_for(epoll, &got, 100) == 1 && got.data.fd == ends[0]);
	char byte;
	read(ends[0], &byte, 1);
	check("not watched any more", epoll_ctl(epoll, EPOLL_CTL_DEL, ends[0], NULL) == 0
		&& epoll_ctl(epoll, EPOLL_CTL_DEL, ends[0], NULL) < 0 && errno == ENOENT);

	event.events = EPOLLIN;
	epoll_ctl(epoll, EPOLL_CTL_MOD, counter, &event);
	pthread_t thread;
	pthread_create(&thread, NULL, wake_later, NULL);
	check("woken by another thread", wait_for(epoll, &got, 2000) == 1 && got.data.u64 == 0x123456789ABCull);
	pthread_join(thread, NULL);

	check("close_range CLOSE_RANGE_CLOEXEC", syscall(436, counter, counter, CLOSE_RANGE_CLOEXEC) == 0
		&& (fcntl(counter, F_GETFD) & FD_CLOEXEC) != 0);
	check("close_range closes", syscall(436, ends[0], ends[1], 0) == 0 && fcntl(ends[0], F_GETFD) < 0 && errno == EBADF
		&& fcntl(ends[1], F_GETFD) < 0);

	printf("%d failed\n", failed);
	return failed ? 1 : 42;
}
