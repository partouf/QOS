// cctest [URL [HTTPS-URL]]: the port crosscables (ports/crosscables.sh) on
// QOS: Groundfloor's strings, its threads (pthreads) counting under its
// lock, Jumpropes' HTTP client (two threads of its own) fetching URL, by
// default http://10.0.2.2:8181/cctest.txt, and, with Jumpknots, the same
// client over a Jumpknots TLS socket fetching HTTPS-URL, by default
// https://10.0.2.2:8443/cctest.txt (QEMU's user network: the machine QEMU
// runs on, where a web server must serve them; Jumpknots checks no
// certificate, so a self-signed one does). Each check prints a
// line; the last one says how many failed, and the exit code is 0 if none
// did.
#include <Groundfloor/Atoms/Lockable.h>
#include <Groundfloor/Materials/Thread.h>
#include <Groundfloor/Molecules/Callbacks.h>
#include <Groundfloor/Molecules/String.h>
#include <Jumpropes/Common/HttpClient.h>
#include <Jumpropes/Initialize.h>
#include <Jumpropes/LookupCache.h>
#include <Jumpropes/URI.h>
#ifdef CCTEST_JUMPKNOTS
#include <Jumpknots/SSLClientSocket.h>
#include <Jumpknots/SSLInitialize.h>
#endif

#include <cstdio>
#include <cstring>

namespace cctest::detail {

int checks;
int failed;

void check(const char *what, const bool ok)
{
	++checks;
	failed += ok ? 0 : 1;
	printf("cctest: %s %s\n", what, ok ? "ok" : "FAILED");
	fflush(stdout);
}

constexpr int THREADS = 4;
constexpr int ROUNDS = 20;
constexpr int PER_ROUND = 1000;

// A Groundfloor thread: execute() runs in a loop until stop()
class Counter : public Groundfloor::Thread {
public:
	Counter(Groundfloor::Lockable &lock, long &shared) : lock_{lock}, shared_{shared} {}

	void execute() override
	{
		for (int i = 0; i < PER_ROUND; ++i) {
			lock_.lockWhenAvailable();
			shared_ = shared_ + 1;
			lock_.unlock();
		}
		if (++rounds_ == ROUNDS) {
			stop();
		}
	}

private:
	Groundfloor::Lockable &lock_;
	long &shared_;
	int rounds_ = 0;
};

// What the HTTP client delivers (on its own thread)
class Collector {
public:
	void content(Groundfloor::String *data) { received.append(data); }
	void status(int status) { last_status = status; }

	Groundfloor::String received;
	int last_status = 0;
};

// GET url with Jumpropes' client (on socket, if not nullptr); true if it
// came back 200 with content
bool fetch(Jumpropes::LookupCache &lookup, const char *url, Jumpropes::BaseSocket *socket)
{
	Jumpropes::URI uri(&lookup);
	uri.parseUri(url);
	JumpropesCommon::HttpClient client(&lookup);
	Collector collector;
	client.onContent += GFCreateNotify(Groundfloor::String *, Collector, &collector, &Collector::content);
	client.onStatusUpdate += GFCreateNotify(int, Collector, &collector, &Collector::status);
	client.get(&uri, true, socket);
	printf("cctest: GET %s: HTTP status %d, %u bytes\n", url, client.header.httpstatus, collector.received.getLength());
	if (collector.received.getLength() > 0) {
		printf("cctest: %s\n", collector.received.getValue());
	}
	return client.header.httpstatus == 200 && collector.received.getLength() > 0;
}

} // namespace cctest::detail

int main(int argc, char **argv)
{
	namespace t = cctest::detail;

	Groundfloor::String text("Cross");
	text.append("cables", 6);
	t::check("Groundfloor strings", text.getLength() == 11 && std::strcmp(text.getValue(), "Crosscables") == 0
		&& text.startsWith("Cross", 5) && text.endsWith("cables", 6));

	Groundfloor::Lockable lock;
	long shared = 0;
	t::Counter *counters[t::THREADS];
	for (auto &counter : counters) {
		counter = new t::Counter(lock, shared);
		counter->start();
	}
	for (auto *counter : counters) {
		counter->waitWhileRunning();
		delete counter;
	}
	printf("cctest: counted %ld (of %d)\n", shared, t::THREADS * t::ROUNDS * t::PER_ROUND);
	t::check("Groundfloor threads under a Lockable", shared == t::THREADS * t::ROUNDS * t::PER_ROUND);

	const char *url = argc > 1 ? argv[1] : "http://10.0.2.2:8181/cctest.txt";
	t::check("Jumpropes initialised", Jumpropes::initJumpropes());
	Jumpropes::LookupCache lookup;
	t::check("Jumpropes HTTP GET", t::fetch(lookup, url, nullptr));

#ifdef CCTEST_JUMPKNOTS
	const char *secure_url = argc > 2 ? argv[2] : "https://10.0.2.2:8443/cctest.txt";
	t::check("Jumpknots initialised", Jumpknots::initJumpknots());
	auto *tls = new Jumpknots::SSLClientSocket();	// the client keeps it (an alternate socket isn't freed there)
	t::check("Jumpknots HTTPS GET", t::fetch(lookup, secure_url, tls));
	delete tls;
#else
	printf("cctest: built without Jumpknots: no HTTPS\n");
#endif

	printf("cctest: %d checks, %d failed\n", t::checks, t::failed);
	fflush(stdout);
	return t::failed == 0 ? 0 : 1;
}
