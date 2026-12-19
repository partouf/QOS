/* unixtest: local sockets (AF_UNIX streams) between two programs, and
   SCM_RIGHTS passing a memfd and a socket. Plain C: built as a QOS program
   (libposix) and for Linux, to run there and with bin/linux; the results
   must be the same. Prints with write. Exits with 42 if all is well. */
#define _GNU_SOURCE
#include <errno.h>
#include <poll.h>
#include <stddef.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <unistd.h>

#define PATH "/tmp/unixtest.sock"
#define BLOCK 8192

static int failed;

static void check(const char *what, int ok)
{
	write(1, ok ? "pass " : "FAIL ", 5);
	write(1, what, strlen(what));
	write(1, "\n", 1);
	failed += !ok;
}

static socklen_t address_of(struct sockaddr_un *address)
{
	memset(address, 0, sizeof(*address));
	address->sun_family = AF_UNIX;
	strcpy(address->sun_path, PATH);
	return (socklen_t)(offsetof(struct sockaddr_un, sun_path) + strlen(PATH) + 1);
}

static unsigned char pattern(int at) { return (unsigned char)(at * 7 + at / 251); }

/* The child: connects, passes a memfd it filled and one end of a
   socketpair (over which it then writes), waits for the parent's ack */
static int child(void)
{
	struct sockaddr_un address;
	const socklen_t length = address_of(&address);
	const int stream = socket(AF_UNIX, SOCK_STREAM, 0);
	if (stream < 0 || connect(stream, (struct sockaddr *)&address, length) != 0)
		return 10;
	const int memory = memfd_create("unixtest", 0);
	if (memory < 0 || ftruncate(memory, BLOCK) != 0)
		return 11;
	unsigned char *bytes = mmap(0, BLOCK, PROT_READ | PROT_WRITE, MAP_SHARED, memory, 0);
	if (bytes == MAP_FAILED)
		return 12;
	for (int i = 0; i < BLOCK; ++i)
		bytes[i] = pattern(i);
	int pair[2];
	if (socketpair(AF_UNIX, SOCK_STREAM, 0, pair) != 0)
		return 13;
	char one = 'M';
	struct iovec part = {.iov_base = &one, .iov_len = 1};
	union {
		char buffer[CMSG_SPACE(2 * sizeof(int))];
		struct cmsghdr align;
	} control;
	memset(&control, 0, sizeof(control));
	struct msghdr message = {.msg_iov = &part, .msg_iovlen = 1, .msg_control = control.buffer, .msg_controllen = sizeof(control.buffer)};
	struct cmsghdr *header = CMSG_FIRSTHDR(&message);
	header->cmsg_level = SOL_SOCKET;
	header->cmsg_type = SCM_RIGHTS;
	header->cmsg_len = CMSG_LEN(2 * sizeof(int));
	const int passed[2] = {memory, pair[1]};
	memcpy(CMSG_DATA(header), passed, sizeof(passed));
	if (sendmsg(stream, &message, 0) != 1)
		return 14;
	close(pair[1]); /* on its way: the parent holds it next */
	if (write(pair[0], "via passed", 10) != 10)
		return 15;
	char ack = 0;
	if (read(stream, &ack, 1) != 1 || ack != 'A')
		return 16;
	close(pair[0]);
	close(stream);
	return 0;
}

int main(void)
{
	int pair[2];
	check("socketpair", socketpair(AF_UNIX, SOCK_STREAM, 0, pair) == 0);
	char buffer[64];
	check("socketpair: there and back", write(pair[0], "ping", 4) == 4 && read(pair[1], buffer, sizeof(buffer)) == 4
		&& write(pair[1], "pong", 4) == 4 && read(pair[0], buffer, sizeof(buffer)) == 4 && memcmp(buffer, "pong", 4) == 0);
	close(pair[1]);
	check("the end after the other side closed", read(pair[0], buffer, sizeof(buffer)) == 0);
	close(pair[0]);

	struct sockaddr_un address;
	const socklen_t length = address_of(&address);
	unlink(PATH);
	const int nobody = socket(AF_UNIX, SOCK_STREAM, 0);
	check("nobody listens", connect(nobody, (struct sockaddr *)&address, length) != 0);
	close(nobody);
	const int listener = socket(AF_UNIX, SOCK_STREAM, 0);
	check("bind and listen", bind(listener, (struct sockaddr *)&address, length) == 0 && listen(listener, 4) == 0);
	const int again = socket(AF_UNIX, SOCK_STREAM, 0);
	check("the name taken", bind(again, (struct sockaddr *)&address, length) != 0 && errno == EADDRINUSE);
	close(again);

	const pid_t pid = fork();
	if (pid == 0)
		_exit(child());
	const int stream = accept(listener, 0, 0);
	check("accept", stream >= 0);
	struct pollfd wanted = {.fd = stream, .events = POLLIN};
	check("poll: readable", poll(&wanted, 1, 3000) == 1 && (wanted.revents & POLLIN) != 0);

	char one = 0;
	struct iovec part = {.iov_base = &one, .iov_len = 1};
	union {
		char buffer[CMSG_SPACE(4 * sizeof(int))];
		struct cmsghdr align;
	} control;
	struct msghdr message = {.msg_iov = &part, .msg_iovlen = 1, .msg_control = control.buffer, .msg_controllen = sizeof(control.buffer)};
	const long got = recvmsg(stream, &message, 0);
	struct cmsghdr *header = CMSG_FIRSTHDR(&message);
	int passed[2] = {-1, -1};
	const int has_two = got == 1 && one == 'M' && header != 0 && header->cmsg_level == SOL_SOCKET
		&& header->cmsg_type == SCM_RIGHTS && header->cmsg_len == CMSG_LEN(2 * sizeof(int));
	if (has_two)
		memcpy(passed, CMSG_DATA(header), sizeof(passed));
	check("recvmsg: a byte and two descriptors", has_two && passed[0] >= 0 && passed[1] >= 0 && (message.msg_flags & MSG_CTRUNC) == 0);

	struct stat status;
	check("the memfd's size", has_two && fstat(passed[0], &status) == 0 && status.st_size == BLOCK);
	const unsigned char *bytes = has_two ? mmap(0, BLOCK, PROT_READ, MAP_SHARED, passed[0], 0) : MAP_FAILED;
	int same = bytes != MAP_FAILED;
	for (int i = 0; same && i < BLOCK; ++i)
		same = bytes[i] == pattern(i);
	check("the memfd's block, as the other program wrote it", same);

	long total = 0;
	while (has_two && total < 10) {
		const long more = read(passed[1], buffer + total, sizeof(buffer) - total);
		if (more <= 0)
			break;
		total += more;
	}
	check("the passed socket works", total == 10 && memcmp(buffer, "via passed", 10) == 0);
	check("ack", write(stream, "A", 1) == 1);
	int status_code = 0;
	check("the child", waitpid(pid, &status_code, 0) == pid && WIFEXITED(status_code) && WEXITSTATUS(status_code) == 0);
	check("the end of the passed socket", has_two && read(passed[1], buffer, sizeof(buffer)) == 0);
	close(passed[0]);
	close(passed[1]);
	close(stream);
	close(listener);
	unlink(PATH);
	write(1, failed ? "unixtest: FAILED\n" : "unixtest: all passed\n", failed ? 17 : 21);
	return failed ? 1 : 42;
}
