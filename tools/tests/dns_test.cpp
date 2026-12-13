// Host test of musl's resolver as libposix uses it (third_party/musl:
// QOS's entry __qos_lookup_dns, musl's lookup_name.c DNS part, res_mkquery,
// dns_parse, dn_expand; tools/tests/run.sh): well-formed and malformed
// answers, names, query IDs, and random answers under the sanitizers. The
// network and resolv.conf are replaced (dns_stubs.c): every query gets
// the answer the test sets.
#include <netdb.h>

#include <array>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <random>
#include <set>
#include <string>
#include <string_view>
#include <vector>

extern "C" {
int __qos_lookup_dns(const char *name, unsigned char (*addresses)[4], int max, char *canonical);
extern unsigned char dns_test_answer[4800];
extern int dns_test_answer_length;
extern int dns_test_queries;
extern unsigned char dns_test_query[512];
extern int dns_test_query_length;
}

namespace {

int checks = 0;
int failed = 0;

void check(const bool ok, const std::string &what)
{
	++checks;
	if (!ok) {
		++failed;
		std::printf("FAILED: %s\n", what.c_str());
	}
}

constexpr int MAX = 16;	// libposix's MAX_ADDRESSES

struct Result {
	int count;	// or an EAI_ code
	std::vector<std::array<std::uint8_t, 4>> addresses;
	std::string canonical;
};

Result look_up(const char *name)
{
	unsigned char addresses[MAX][4];
	char canonical[256];
	std::memset(canonical, 'X', sizeof(canonical));
	Result result{__qos_lookup_dns(name, addresses, MAX, canonical), {}, {}};
	for (int i = 0; i < result.count; ++i) {
		result.addresses.push_back({addresses[i][0], addresses[i][1], addresses[i][2], addresses[i][3]});
	}
	if (result.count > 0) {
		const auto *end = static_cast<const char *>(std::memchr(canonical, '\0', sizeof(canonical)));
		result.canonical = end != nullptr ? std::string(canonical, static_cast<std::size_t>(end - canonical)) : std::string{"(not terminated)"};
	}
	return result;
}

// Every query answered with answer (nothing: no answer at all)
void answer_with(const std::vector<std::uint8_t> &answer)
{
	dns_test_answer_length = static_cast<int>(std::min(answer.size(), sizeof(dns_test_answer)));
	if (dns_test_answer_length != 0) {
		std::memcpy(dns_test_answer, answer.data(), static_cast<std::size_t>(dns_test_answer_length));
	}
}

void no_answer()
{
	dns_test_answer_length = -1;
}

// A DNS message, built up
struct Message {
	std::vector<std::uint8_t> bytes;

	void u8(const unsigned value) { bytes.push_back(static_cast<std::uint8_t>(value)); }
	void u16(const unsigned value) { u8(value >> 8); u8(value & 0xFF); }
	void u32(const std::uint32_t value) { u16(value >> 16); u16(value & 0xFFFF); }
	void name(const std::string_view text)
	{
		std::size_t start = 0;
		while (start < text.size()) {
			const auto dot = text.find('.', start);
			const auto label = text.substr(start, dot == std::string_view::npos ? std::string_view::npos : dot - start);
			u8(static_cast<unsigned>(label.size()));
			bytes.insert(bytes.end(), label.begin(), label.end());
			if (dot == std::string_view::npos) {
				break;
			}
			start = dot + 1;
		}
		u8(0);
	}
	// Header and the question for name (type A); rcode and answer count as given
	static Message answer(const std::string_view question, const unsigned rcode, const unsigned answers)
	{
		Message message;
		message.u16(0x1234);
		message.u16(0x8180 | rcode);
		message.u16(1);
		message.u16(answers);
		message.u16(0);
		message.u16(0);
		message.name(question);
		message.u16(1);
		message.u16(1);
		return message;
	}
	// A record for the question's name (a pointer to offset 12)
	void record(const unsigned type, const std::vector<std::uint8_t> &data, const unsigned length)
	{
		u16(0xC00C);
		u16(type);
		u16(1);
		u32(60);
		u16(length);
		bytes.insert(bytes.end(), data.begin(), data.end());
	}
	void a(const std::array<std::uint8_t, 4> &address) { record(1, {address.begin(), address.end()}, 4); }
	void cname(const std::string_view target)
	{
		Message encoded;
		encoded.name(target);
		record(5, encoded.bytes, static_cast<unsigned>(encoded.bytes.size()));
	}
};

void test_answers()
{
	auto two = Message::answer("host.example", 0, 2);
	two.a({192, 0, 2, 1});
	two.a({192, 0, 2, 2});
	answer_with(two.bytes);
	auto result = look_up("host.example");
	check(result.count == 2 && result.addresses[0] == std::array<std::uint8_t, 4>{192, 0, 2, 1}
			&& result.addresses[1] == std::array<std::uint8_t, 4>{192, 0, 2, 2} && result.canonical == "host.example",
		"two addresses");

	auto aliased = Message::answer("www.example", 0, 2);
	aliased.cname("real.example");
	aliased.a({192, 0, 2, 3});
	answer_with(aliased.bytes);
	result = look_up("www.example");
	check(result.count == 1 && result.canonical == "real.example", "a CNAME is the canonical name");

	answer_with(Message::answer("none.example", 3, 0).bytes);
	check(look_up("none.example").count == EAI_NONAME, "NXDOMAIN: EAI_NONAME");
	answer_with(Message::answer("fail.example", 2, 0).bytes);
	check(look_up("fail.example").count == EAI_AGAIN, "SERVFAIL: EAI_AGAIN");
	answer_with(Message::answer("refused.example", 5, 0).bytes);
	check(look_up("refused.example").count == EAI_FAIL, "REFUSED: EAI_FAIL");
	no_answer();
	check(look_up("silent.example").count == EAI_AGAIN, "no answer: EAI_AGAIN");

	auto alias_only = Message::answer("alias.example", 0, 1);
	alias_only.cname("elsewhere.example");
	answer_with(alias_only.bytes);
	check(look_up("alias.example").count == EAI_NODATA, "only a CNAME: EAI_NODATA");

	auto ipv6 = Message::answer("six.example", 0, 1);
	ipv6.record(28, std::vector<std::uint8_t>(16, 0x20), 16);
	answer_with(ipv6.bytes);
	check(look_up("six.example").count == EAI_NODATA, "an AAAA record isn't an IPv4 address");

	auto many = Message::answer("many.example", 0, 60);
	for (unsigned i = 0; i < 60; ++i) {
		many.a({198, 51, 100, static_cast<std::uint8_t>(i)});
	}
	answer_with(many.bytes);
	result = look_up("many.example");
	check(result.count == MAX && result.addresses[MAX - 1] == std::array<std::uint8_t, 4>{198, 51, 100, MAX - 1},
		"60 addresses: the first 16");
}

void test_malformed()
{
	auto whole = Message::answer("cut.example", 0, 1);
	whole.a({192, 0, 2, 4});
	for (std::size_t length = 0; length < whole.bytes.size(); ++length) {
		answer_with({whole.bytes.begin(), whole.bytes.begin() + static_cast<long>(length)});
		const auto count = look_up("cut.example").count;
		check(count <= 0, "cut off after " + std::to_string(length) + " bytes: no address");
	}

	auto too_long = Message::answer("long.example", 0, 1);
	too_long.record(1, {192, 0, 2, 5}, 0xFFFF);
	answer_with(too_long.bytes);
	check(look_up("long.example").count == EAI_NODATA, "rdlength past the end");

	auto five = Message::answer("five.example", 0, 1);
	five.record(1, {192, 0, 2, 6, 0}, 5);
	answer_with(five.bytes);
	check(look_up("five.example").count == EAI_NODATA, "an A record of 5 bytes");

	auto counted = Message::answer("count.example", 0, 60000);
	counted.a({192, 0, 2, 7});
	answer_with(counted.bytes);
	check(look_up("count.example").count == 1, "60000 answers claimed, one there");

	auto questions = Message::answer("questions.example", 0, 1);
	questions.bytes[4] = 0xFF;
	questions.bytes[5] = 0xFF;
	questions.a({192, 0, 2, 8});
	answer_with(questions.bytes);
	check(look_up("questions.example").count <= 0, "65535 questions claimed");

	// a CNAME whose name points at itself, then an address
	auto loop = Message::answer("loop.example", 0, 2);
	const auto self = static_cast<unsigned>(loop.bytes.size() + 12);
	loop.record(5, {static_cast<std::uint8_t>(0xC0 | (self >> 8)), static_cast<std::uint8_t>(self & 0xFF)}, 2);
	loop.a({192, 0, 2, 9});
	answer_with(loop.bytes);
	auto result = look_up("loop.example");
	check(result.count == 1 && result.canonical == "loop.example", "a CNAME pointing at itself is ignored");

	// a CNAME pointing past the message
	auto outside = Message::answer("outside.example", 0, 2);
	outside.record(5, {0xC0 | 0x3F, 0xFF}, 2);
	outside.a({192, 0, 2, 10});
	answer_with(outside.bytes);
	result = look_up("outside.example");
	check(result.count == 1 && result.canonical == "outside.example", "a CNAME pointing past the end is ignored");

	// a CNAME of 300 characters, by chained labels (the name may hold 255)
	auto huge = Message::answer("huge.example", 0, 2);
	std::string target;
	for (int i = 0; i < 5; ++i) {
		target += (i ? "." : "") + std::string(60, static_cast<char>('a' + i));
	}
	huge.cname(target);
	huge.a({192, 0, 2, 11});
	answer_with(huge.bytes);
	result = look_up("huge.example");
	check(result.count == 1 && result.canonical == "huge.example", "a CNAME over 255 characters is ignored");

	// a CNAME with characters a host name can't have
	auto odd = Message::answer("odd.example", 0, 2);
	odd.cname("a b/c");
	odd.a({192, 0, 2, 12});
	answer_with(odd.bytes);
	result = look_up("odd.example");
	check(result.count == 1 && result.canonical == "odd.example", "a CNAME with spaces is ignored");

	answer_with({0x12, 0x34, 0x81});
	check(look_up("tiny.example").count == EAI_AGAIN, "3 bytes: no answer");
	answer_with({0x12, 0x34, 0x81, 0x80, 0, 0, 0, 0, 0, 0, 0, 0});
	check(look_up("header.example").count == EAI_NODATA, "a header only");
}

void test_names()
{
	auto any = Message::answer("x", 0, 1);
	any.a({192, 0, 2, 20});
	answer_with(any.bytes);

	dns_test_queries = 0;
	check(look_up("").count == EAI_NONAME && dns_test_queries == 0, "an empty name: nothing asked");
	check(look_up(std::string(256, 'a').c_str()).count == EAI_NONAME && dns_test_queries == 0,
		"a name of 256 characters: nothing asked");
	check(look_up(std::string(64, 'a').append(".example").c_str()).count == EAI_NONAME && dns_test_queries == 0,
		"a label of 64 characters: nothing asked");
	check(look_up("a..example").count == EAI_NONAME && dns_test_queries == 0, "an empty label: nothing asked");
	check(look_up("example..").count == EAI_NONAME, "two dots at the end");

	std::string longest;
	while (longest.size() + 6 <= 253) {
		longest += longest.empty() ? "" : ".";
		longest += "abcde";
	}
	check(look_up(longest.c_str()).count == 1 && dns_test_queries == 1, "a name of " + std::to_string(longest.size())
		+ " characters");

	dns_test_queries = 0;
	check(look_up("query.example.").count == 1 && dns_test_queries == 1, "a trailing dot");
	Message expected;
	expected.name("query.example");
	expected.u16(1);
	expected.u16(1);
	check(dns_test_query_length == 12 + static_cast<int>(expected.bytes.size())
			&& std::memcmp(dns_test_query + 12, expected.bytes.data(), expected.bytes.size()) == 0
			&& (dns_test_query[2] & 0x01) != 0,
		"the query: the name, type A, class IN, recursion desired");

	std::set<unsigned> ids;
	for (int i = 0; i < 64; ++i) {
		look_up("id.example");
		ids.insert(dns_test_query[0] * 256u + dns_test_query[1]);
	}
	check(ids.size() >= 60, "query IDs: " + std::to_string(ids.size()) + " different of 64");
}

// Random answers, and valid ones changed at random: nothing may read or
// write out of bounds (the sanitizers), the results stay in range
void test_fuzz()
{
	std::mt19937 random{20261213};
	auto byte = [&] { return static_cast<std::uint8_t>(random() & 0xFF); };
	auto valid = Message::answer("fuzz.example", 0, 3);
	valid.cname("alias.fuzz.example");
	valid.a({192, 0, 2, 30});
	valid.a({192, 0, 2, 31});
	int out_of_range = 0;
	constexpr int ROUNDS = 200000;
	for (int round = 0; round < ROUNDS; ++round) {
		std::vector<std::uint8_t> answer;
		if (round % 2 == 0) {
			answer.resize(random() % 700);
			for (auto &value : answer) {
				value = byte();
			}
			if (answer.size() > 3 && round % 4 == 0) {
				answer[3] &= 0xF0;	// rcode 0: parsed
			}
		} else {
			answer = valid.bytes;
			const auto changes = 1 + random() % 8;
			for (unsigned i = 0; i < changes; ++i) {
				answer[random() % answer.size()] = byte();
			}
			if (random() % 4 == 0) {
				answer.resize(random() % answer.size());
			}
		}
		answer_with(answer);
		const auto result = look_up("fuzz.example");
		if (result.count < -12 || result.count > MAX || (result.count > 0 && result.canonical.size() > 253)) {
			++out_of_range;
		}
	}
	check(out_of_range == 0, std::to_string(ROUNDS) + " random answers: " + std::to_string(out_of_range)
		+ " results out of range");
}

} // namespace

int main()
{
	test_answers();
	test_malformed();
	test_names();
	test_fuzz();
	std::printf("dns: %d checks, %d failed\n", checks, failed);
	return failed;
}
